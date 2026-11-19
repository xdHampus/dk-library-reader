// The demo patrons (mock = "account" | "all"): state kept by Mock in the
// API's own DTO shapes, so the normalizers run as they do live. Rules
// follow Biblo's: loan quotas per format, always-available titles outside
// them up to kBlueMax, no duplicate loans or reservations.
#include <algorithm>
#include <map>

#include "impl.h"
#include "normalize.h"

namespace biblo::detail {

namespace {

class DemoBackend final : public Backend {
public:
    explicit DemoBackend(ClientImpl& c) : c_(c) {}

    bool canReturn() const override { return true; }
    int loanDays() override { return static_cast<int>(num(acct(), "loanDays", 30)); }

    // Any card and PIN. The same card again switches to it; the first new
    // patron starts from account.json, the second from account-2.json, later
    // ones empty.
    Result login(const std::string& card, const std::string&, const std::string& agency) override {
        json known = c_.findCard(agency, card);
        if (!known.is_null()) {
            c_.activate(known);
            c_.session["cardHash"] = c_.cardHash(agency, card);
            c_.saveSession();
            return c_.run("session", json::object());
        }
        size_t n = c_.visibleAccounts().size();
        std::string seed = n == 0 ? "account.json" : n == 1 ? "account-2.json" : "";
        json acc = {{"id", randomHex(8)}, {"signedIn", true}, {"mock", true}, {"agencyId", agency},
                    {"card", maskCard(card)}, {"cardHash", c_.cardHash(agency, card)}, {"seed", seed}};
        c_.activate(acc);
        std::string name = str(acct(), "name");
        c_.session["name"] = name.empty() ? "Reader " + std::to_string(n + 1) : name;
        c_.saveSession();
        return c_.run("session", json::object());
    }

    void signOut() override { c_.mock.reset(); }

    Result loans(json& dtos) override {
        dtos = arr(acct(), "loans");
        return Result::success(nullptr);
    }

    Result reservations(json& dtos) override {
        dtos = arr(acct(), "reservations");
        return Result::success(nullptr);
    }

    Result account(json& acc, json& quotas) override {
        std::string name = str(acct(), "name");
        acc = {{"name", name.empty() ? std::string("Reader") : name}};
        if (acct().contains("email")) acc["email"] = acct()["email"];
        if (acct().contains("phoneNumber")) acc["phoneNumber"] = acct()["phoneNumber"];
        quotas = quotaSummary();
        return Result::success(nullptr);
    }

    Result favoriteIds(std::vector<std::string>& ids) override {
        for (const auto& f : arr(acct(), "favorites"))
            if (f.is_string()) ids.push_back(f.get<std::string>());
        return Result::success(nullptr);
    }

    Result favorites(json& works) override {
        works = json::array();
        std::vector<std::string> ids;
        favoriteIds(ids);
        for (const auto& id : ids) {
            json raw;
            if (c_.get(c_.agencyPath("works/" + id), {}, raw).ok) works.push_back(workFull(obj(raw, "data"), json::array()));
        }
        return Result::success(nullptr);
    }

    Result borrow(const json& args) override {
        std::string id = strArg(args, "id");
        if (id.empty()) return Result::fail("rejected", "No title given");
        json work, rec;
        Result r = c_.rawWork(id, work, rec, formatArg(args));
        if (!r.ok) return r;
        if (hasLoan(arr(acct(), "loans"), id, rec)) return Result::fail("already_loaned", "You already have this on loan");
        std::string fmt = formatOf(obj(rec, "materialType"));
        bool blue = flag(rec, "blueTitle");
        if (blue) {
            int blueLoans = 0;
            for (const auto& l : arr(acct(), "loans"))
                if (flag(field(l, "record"), "blueTitle")) ++blueLoans;
            if (blueLoans >= kBlueMax)
                return Result::fail("quota", "You can have at most 30 always-available titles at a time");
        }
        json q = quotaSummary();
        if (!blue && num(field(q, "remainingLoanQuotas"), fmt.c_str(), 0) <= 0)
            return Result::fail("quota", "You have used all your " +
                                             std::string(fmt == "audiobook" ? "audiobook" : "ebook") + " loans for now");
        json loanDto{{"id", "mock-" + randomHex(12)},
                     {"loanDate", isoTime(now())},
                     {"dueDate", isoTime(now() + int64_t(loanDays()) * 86400)},
                     {"isRenewable", false},
                     {"record", recordStub(work, rec)}};
        list("loans").push_back(loanDto);
        // Borrowing a reserved title consumes the reservation.
        json keep = json::array();
        for (const auto& res : arr(acct(), "reservations"))
            if (str(field(res, "details"), "workId") != id) keep.push_back(res);
        acct()["reservations"] = keep;
        c_.mock.save();
        return Result::success(loan(loanDto));
    }

    Result giveBack(const std::string& loanId) override {
        json keep = json::array();
        bool found = false;
        for (const auto& l : arr(acct(), "loans")) {
            if (str(l, "id") == loanId) found = true;
            else keep.push_back(l);
        }
        if (!found) return Result::fail("not_found", "No such loan");
        acct()["loans"] = keep;
        c_.mock.save();
        return Result::success(json::object());
    }

    Result reserve(const json& args) override {
        std::string id = strArg(args, "id");
        for (const auto& r : arr(acct(), "reservations"))
            if (str(field(r, "details"), "workId") == id)
                return Result::fail("already_reserved", "You have already reserved this");
        json work, rec;
        Result r = c_.rawWork(id, work, rec, formatArg(args));
        if (!r.ok) return r;
        json stub = recordStub(work, rec);
        stub.erase("series");
        stub.erase("isbn");
        int queue = 1 + static_cast<int>(std::hash<std::string>{}(id) % 9);
        json resv{{"id", "mock-" + randomHex(12)},
                  {"reservationDate", isoTime(now())},
                  {"state", "RESERVED"},
                  {"details", stub},
                  {"digital", {{"loanDate", isoTime(now() + int64_t(queue) * 7 * 86400)}}}};
        list("reservations").push_back(resv);
        c_.mock.save();
        return Result::success(reservation(resv));
    }

    Result cancelReservation(const std::string& id) override {
        json keep = json::array();
        for (const auto& r : arr(acct(), "reservations"))
            if (str(r, "id") != id) keep.push_back(r);
        acct()["reservations"] = keep;
        c_.mock.save();
        return Result::success(json::object());
    }

    Result setFavorite(const std::string& workId, bool on) override {
        json keep = json::array();
        for (const auto& f : arr(acct(), "favorites"))
            if (f != workId) keep.push_back(f);
        if (on) keep.push_back(workId);
        acct()["favorites"] = keep;
        c_.mock.save();
        return Result::success(json::object());
    }

    Result messages(json& dtos) override {
        dtos = arr(acct(), "messages");
        return Result::success(nullptr);
    }

    Result markSeen(const std::string& id) override {
        for (auto& m : list("messages"))
            if (str(m, "id") == id && m.is_object()) m["seen"] = true;
        c_.mock.save();
        return Result::success(json::object());
    }

    Result deleteMessages(const std::vector<std::string>& ids) override {
        json keep = json::array();
        for (const auto& m : arr(acct(), "messages"))
            if (std::find(ids.begin(), ids.end(), str(m, "id")) == ids.end()) keep.push_back(m);
        acct()["messages"] = keep;
        c_.mock.save();
        return Result::success(json::object());
    }

    Result fees(json& dtos) override {
        dtos = arr(acct(), "fees");
        return Result::success(nullptr);
    }

    // All or nothing: every id is checked before any loan changes.
    Result renew(const std::vector<std::string>& ids) override {
        json& loans = list("loans");
        for (const auto& id : ids) {
            auto it = std::find_if(loans.begin(), loans.end(), [&](const json& l) { return str(l, "id") == id; });
            if (it == loans.end()) return Result::fail("not_found", "No such loan");
            if (!flag(*it, "isRenewable")) return Result::fail("not_renewable", "This loan can't be renewed");
        }
        json out = json::array();
        for (auto& l : loans) {
            if (std::find(ids.begin(), ids.end(), str(l, "id")) == ids.end()) continue;
            l["dueDate"] = isoTime(parseTime(str(l, "dueDate")) + 30 * 86400);
            l["isRenewable"] = false;  // once
            out.push_back(loan(l));
        }
        c_.mock.save();
        return Result::success(out);
    }

    Result convertReservation(const std::string& rid, const std::string&) override {
        for (const auto& r : arr(acct(), "reservations"))
            if (str(r, "id") == rid) {
                if (str(r, "state") != "READY_FOR_PICKUP") return Result::fail("rejected", "It isn't your turn yet");
                return borrow({{"id", str(field(r, "details"), "workId")}});
            }
        return Result::fail("not_found", "No such reservation");
    }

    Result updateContact(const json& a) override {
        if (a.contains("email")) {
            if (strArg(a, "email").empty()) acct().erase("email");
            else acct()["email"] = {{"emailAddress", strArg(a, "email")}, {"receiveNotification", flagOr(a, "emailNotify", true)}};
        } else if (a.contains("emailNotify") && field(acct(), "email").is_object()) {
            acct()["email"]["receiveNotification"] = flagOr(a, "emailNotify", true);
        }
        if (a.contains("phone")) {
            if (strArg(a, "phone").empty()) acct().erase("phoneNumber");
            else acct()["phoneNumber"] = {{"phoneNumber", strArg(a, "phone")}, {"receiveNotification", flagOr(a, "phoneNotify", true)}};
        } else if (a.contains("phoneNotify") && field(acct(), "phoneNumber").is_object()) {
            acct()["phoneNumber"]["receiveNotification"] = flagOr(a, "phoneNotify", true);
        }
        c_.mock.save();
        return Result::success(json::object());
    }

    Result changePin(const std::string& oldPin, const std::string& newPin) override {
        std::string current = str(acct(), "pin");
        if (current.empty()) current = "1234";
        if (oldPin != current) return Result::fail("wrong_credentials", "Wrong current PIN");
        acct()["pin"] = newPin;
        c_.mock.save();
        return Result::success(json::object());
    }

private:
    ClientImpl& c_;

    json& acct() { return c_.mock.account(); }

    // A list in the patron's state, made an array if it is anything else.
    json& list(const char* key) {
        json& v = acct()[key];
        if (!v.is_array()) v = json::array();
        return v;
    }

    json quotaSummary() {
        json q = obj(acct(), "quotas");
        if (!q["totalLoanQuotas"].is_object()) q["totalLoanQuotas"] = {{"ebook", 4}, {"audiobook", 4}};
        if (!q["totalReservationQuotas"].is_object()) q["totalReservationQuotas"] = {{"ebook", 3}, {"audiobook", 3}};
        std::map<std::string, int64_t> used, usedRes;
        for (const auto& l : arr(acct(), "loans")) {
            const json rec = obj(l, "record");
            if (flag(rec, "blueTitle")) continue;  // outside the quota
            ++used[formatOf(obj(rec, "materialType"))];
        }
        for (const auto& r : arr(acct(), "reservations")) ++usedRes[formatOf(obj(obj(r, "details"), "materialType"))];
        json out = q;
        out["remainingLoanQuotas"] = json::object();
        out["remainingReservationQuotas"] = json::object();
        for (const char* f : {"ebook", "audiobook"}) {
            out["remainingLoanQuotas"][f] = num(q["totalLoanQuotas"], f, 0) - used[f];
            out["remainingReservationQuotas"][f] = num(q["totalReservationQuotas"], f, 0) - usedRes[f];
        }
        return out;
    }

    // The record part of a LoanDto or ReservationItemDto for this edition.
    static json recordStub(const json& work, const json& rec) {
        json creators = arr(work, "creators");
        json out{{"recordId", str(rec, "recordId")},
                 {"workId", str(work, "id")},
                 {"title", str(work, "title")},
                 {"materialType", obj(rec, "materialType")},
                 {"blueTitle", flag(rec, "blueTitle")},
                 {"series", false}};
        std::string cover = str(rec, "coverUrl");
        if (cover.empty()) cover = str(work, "coverUrl");
        if (!cover.empty()) out["coverUrl"] = cover;
        if (!creators.empty() && creators[0].is_string()) out["author"] = creators[0];
        std::string year = str(rec, "year");
        if (!year.empty()) out["publishYear"] = year;
        std::string isbn = str(rec, "isbn");
        if (!isbn.empty()) out["isbn"] = isbn;
        return out;
    }
};

}  // namespace

std::unique_ptr<Backend> makeDemoBackend(ClientImpl& c) { return std::make_unique<DemoBackend>(c); }

}  // namespace biblo::detail
