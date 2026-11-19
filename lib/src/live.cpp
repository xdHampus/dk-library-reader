// The patron operations against the real Biblo API (Bearer token).
#include "appid.h"
#include "impl.h"
#include "normalize.h"
#include "weblogin.h"

namespace biblo::detail {

namespace {

class LiveBackend final : public Backend {
public:
    explicit LiveBackend(ClientImpl& c) : c_(c) {}

    // Biblo has no early return: the return endpoint is Mit Biblo's (403
    // for app type biblo). Loans end by themselves.
    bool canReturn() const override { return false; }
    int loanDays() override { return 30; }

    // login.bib.dk's library form, then the authorization code for tokens.
    Result login(const std::string& card, const std::string& pin, const std::string& agency) override {
        Result url = c_.run("login_url", {{"agency", agency}});
        if (!url.ok) return url;
        WebLoginResult web = webLogin(str(url.data, "url"), card, pin, c_.cfg.caBundle, "");
        if (!web.ok) {
            std::string code = web.kind == "credentials" ? "wrong_credentials"
                             : web.kind == "network" ? "network" : "login_failed";
            return Result::fail(code, web.error);
        }
        return c_.exchangeCode(web.code, agency, card);
    }

    void signOut() override {
        if (str(c_.session, "accessToken").empty()) return;
        HttpRequest req;
        req.method = "POST";
        req.path = "v1/auth/logout";
        req.contentType = "application/json";
        req.body = json{{"accessToken", str(c_.session, "accessToken")}}.dump();
        c_.sendAuth(req);  // best effort: the local session goes regardless
    }

    Result loans(json& dtos) override { return list("account/loans", dtos); }
    Result reservations(json& dtos) override { return list("account/reservations", dtos); }

    Result account(json& acc, json& quotas) override {
        json raw;
        Result r = c_.get(c_.agencyPath("account"), {}, raw, true);
        if (!r.ok) return r;
        acc = obj(raw, "data");
        if (c_.get(c_.agencyPath("account/quotas"), {}, raw, true).ok) quotas = obj(raw, "data");
        return Result::success(nullptr);
    }

    Result favoriteIds(std::vector<std::string>& ids) override {
        json raw;
        Result r = c_.get("v1/user/favorites", {}, raw, true);
        if (!r.ok) return r;
        for (const auto& w : arr(raw, "data")) ids.push_back(str(w, "id"));
        return r;
    }

    Result favorites(json& works) override {
        json raw;
        Result r = c_.get("v1/user/favorites", {}, raw, true);
        if (!r.ok) return r;
        works = json::array();
        for (const auto& w : arr(raw, "data")) works.push_back(workFull(w, json::array()));
        return r;
    }

    // Creating the loan needs no keys (those are exchanged when a reader
    // opens the book), so this borrows for real. Borrowing what is already
    // on loan answers 200 with the existing loan; that is reported as
    // already_loaned rather than as a new loan.
    Result borrow(const json& a) override {
        std::string id = strArg(a, "id");
        json work, rec;
        Result r = c_.rawWork(id, work, rec, formatArg(a));
        if (!r.ok) return r;
        json current;
        if (loans(current).ok && hasLoan(current, id, rec))
            return Result::fail("already_loaned", "You already have this on loan");
        HttpRequest req;
        req.method = "POST";
        req.path = c_.agencyPath("account/loans");
        req.contentType = "application/json";
        req.body = json{{"recordId", str(rec, "recordId")}}.dump();
        json raw;
        r = c_.api(req, &raw, true);
        if (!r.ok) {
            if (r.status == 409) return Result::fail("already_loaned", "You already have this on loan", r.status);
            if (r.status == 422 || r.status == 403) r.code = "quota";
            return r;
        }
        return Result::success(loan(obj(raw, "data")));
    }

    Result giveBack(const std::string&) override {
        return Result::fail("unsupported",
                            "Biblo loans can't be returned early. They end by themselves when the loan period is over.");
    }

    Result reserve(const json& a) override {
        std::string id = strArg(a, "id");
        json work, rec;
        Result r = c_.rawWork(id, work, rec, formatArg(a));
        if (!r.ok) return r;
        // Reserving an e-book that is available borrows it on the spot (seen
        // 2026-11-18), so only reserve what is actually out.
        json status;
        if (c_.get(c_.agencyPath("works/" + id + "/material-type-status"), {}, status).ok)
            for (const auto& s : arr(status, "data"))
                if (formatOf(obj(s, "materialType")) == formatOf(obj(rec, "materialType")) && flag(s, "available"))
                    return Result::fail("available", "It's available now, so there's nothing to reserve");
        HttpRequest req;
        req.method = "POST";
        req.path = c_.agencyPath("account/reservations");
        req.contentType = "application/json";
        req.body = json{{"recordIds", {str(rec, "recordId")}}}.dump();
        json raw;
        r = c_.api(req, &raw, true);
        if (!r.ok) return r;
        const json d = arr(raw, "data");
        return Result::success(d.empty() ? json::object() : reservation(d[0]));
    }

    Result cancelReservation(const std::string& id) override {
        HttpRequest req;
        req.method = "DELETE";
        req.path = c_.agencyPath("account/reservations");
        req.query = {{"reservationIds", id}};
        return c_.api(req, nullptr, true);
    }

    Result setFavorite(const std::string& workId, bool on) override {
        HttpRequest req;
        if (on) {
            req.method = "PUT";
            req.path = "v1/user/favorites";
            req.contentType = "application/json";
            req.body = json{{"workId", workId}}.dump();
        } else {
            req.method = "DELETE";
            req.path = "v1/user/favorites/" + workId;
        }
        return c_.api(req, nullptr, true);
    }

    Result messages(json& dtos) override {
        json raw;
        Result r = c_.get("v1/user/messages", {}, raw, true);
        if (!r.ok) return r;
        dtos = arr(obj(raw, "data"), "messages");
        return r;
    }

    Result markSeen(const std::string& id) override {
        HttpRequest req;
        req.method = "PUT";
        req.path = "v1/user/messages/" + id + "/mark-as-seen";
        return c_.api(req, nullptr, true);
    }

    Result deleteMessages(const std::vector<std::string>& ids) override {
        HttpRequest req;
        req.method = "DELETE";
        req.path = "v1/user/messages";
        for (const auto& id : ids) req.query.emplace_back("messageIds", id);
        return c_.api(req, nullptr, true);
    }

    Result fees(json& dtos) override { return list("account/fees", dtos); }

    Result renew(const std::vector<std::string>& ids) override {
        HttpRequest req;
        req.method = "POST";
        req.path = c_.agencyPath("account/loans/renew");
        for (const auto& id : ids) req.query.emplace_back("loanIds", id);
        json raw;
        Result r = c_.api(req, &raw, true);
        if (!r.ok) return r;
        json out = json::array();
        for (const auto& x : arr(raw, "data")) out.push_back(loan(obj(x, "loanDetails")));
        return Result::success(out);
    }

    // A ready digital reservation becomes a loan through its claim.
    Result convertReservation(const std::string& rid, const std::string& claimId) override {
        std::string claim = claimId;
        if (claim.empty()) {
            json list;
            if (reservations(list).ok)
                for (const auto& r : list)
                    if (str(r, "id") == rid) claim = str(field(r, "claim"), "id");
        }
        if (claim.empty()) return Result::fail("rejected", "It isn't your turn yet");
        HttpRequest req;
        req.method = "POST";
        req.path = c_.agencyPath("account/reservations/convert");
        req.contentType = "application/json";
        req.body = json{{"claimIds", {claim}}}.dump();
        json raw;
        Result r = c_.api(req, &raw, true);
        if (!r.ok) return r;
        for (const auto& x : arr(raw, "data"))
            if (!flagOr(x, "success", false)) return Result::fail("rejected", "The library couldn't lend it right now");
        return Result::success({{"reservationId", rid}});
    }

    // The server wants the address (or number) with every change, even a
    // reminder toggle, so the current one is filled in.
    Result updateContact(const json& a) override {
        json current;
        if (c_.get(c_.agencyPath("account"), {}, current, true).ok) current = obj(current, "data");
        const json curEmail = field(current, "email");
        const json curPhone = field(current, "phoneNumber");
        json body = json::object();
        if (a.contains("email") || a.contains("emailNotify")) {
            if (a.contains("email") && strArg(a, "email").empty()) {
                body["email"] = nullptr;
            } else {
                json e = json::object();
                e["address"] = a.contains("email") ? strArg(a, "email") : str(curEmail, "emailAddress");
                if (str(e, "address").empty()) return Result::fail("rejected", "There is no email address to change");
                if (!a.contains("emailNotify") && curEmail.is_object())
                    e["receiveNotification"] = flag(curEmail, "receiveNotification");
                if (a.contains("emailNotify")) e["receiveNotification"] = flagOr(a, "emailNotify", true);
                body["email"] = e;
            }
        }
        if (a.contains("phone") || a.contains("phoneNotify")) {
            if (a.contains("phone") && strArg(a, "phone").empty()) {
                body["phone"] = nullptr;
            } else {
                json p = json::object();
                p["number"] = a.contains("phone") ? strArg(a, "phone") : str(curPhone, "phoneNumber");
                if (str(p, "number").empty()) return Result::fail("rejected", "There is no phone number to change");
                if (!a.contains("phoneNotify") && curPhone.is_object())
                    p["receiveNotification"] = flag(curPhone, "receiveNotification");
                if (a.contains("phoneNotify")) p["receiveNotification"] = flagOr(a, "phoneNotify", true);
                body["phone"] = p;
            }
        }
        HttpRequest req;
        req.method = "PATCH";
        req.path = c_.agencyPath("account");
        req.contentType = "application/json";
        req.body = body.dump();
        return c_.api(req, nullptr, true);
    }

    Result changePin(const std::string& oldPin, const std::string& newPin) override {
        HttpRequest req;
        req.method = "PUT";
        req.path = c_.agencyPath("account/pincode");
        req.contentType = "application/json";
        req.body = json{{"pincode", newPin}, {"oldPincode", oldPin}}.dump();
        Result r = c_.api(req, nullptr, true);
        // Best effort only: other copies of the PINs (the caller's, the HTTP
        // stack's, freed heap) are not cleared.
        for (auto& ch : req.body) ch = 0;
        return r;
    }

private:
    ClientImpl& c_;

    Result list(const std::string& rest, json& out) {
        json raw;
        Result r = c_.get(c_.agencyPath(rest), {}, raw, true);
        if (r.ok) {
            out = field(raw, "data");
            if (!out.is_array()) return Result::fail("server", "The library returned an invalid list");
        }
        return r;
    }
};

}  // namespace

std::unique_ptr<Backend> makeLiveBackend(ClientImpl& c) { return std::make_unique<LiveBackend>(c); }

}  // namespace biblo::detail
