// The signed-in operations, written once against a Backend (live.cpp,
// demo.cpp). Each takes an optional `account`; see registerPatronOps.
#include <algorithm>

#include "impl.h"
#include "normalize.h"

namespace biblo::detail {

Result ClientImpl::patronLoans() {
    json raw, out = json::array();
    Result r = patronList("loans", raw);
    if (r.ok) {
        for (const auto& item : raw) out.push_back(loan(item));
#ifdef BIBLO_LOAN_READER
        reconcileOfflineLoans(out);
        markSavedLoans(out);
#endif
    } else {
#ifdef BIBLO_LOAN_READER
        if (r.code == "network" || r.code == "server") out = savedLoans();
#endif
        if (out.empty()) return r;
    }
    std::sort(out.begin(), out.end(), [](const json& a, const json& b) {
        return num(a, "dueDate", 0) < num(b, "dueDate", 0);
    });
    return Result::success(out);
}

bool hasLoan(const json& loans, const std::string& workId, const json& rec) {
    std::string recordId = str(rec, "recordId");
    std::string fmt = formatOf(obj(rec, "materialType"));
    for (const auto& l : loans) {
        const json lr = obj(l, "record");
        if (!recordId.empty() && str(lr, "recordId") == recordId) return true;
        if (str(lr, "workId") != workId) continue;
        if (!lr.contains("materialType") || formatOf(field(lr, "materialType")) == fmt) return true;
    }
    return false;
}

Result ClientImpl::patronList(const std::string& which, json& dtos) {
    if (!signedIn()) return Result::fail("unauthorized", "Sign in to see this");
    return which == "loans" ? backend->loans(dtos) : backend->reservations(dtos);
}

namespace {

std::vector<std::string> stringList(const json& a, const char* key) {
    std::vector<std::string> out;
    for (const auto& i : arr(a, key))
        if (i.is_string()) out.push_back(i.get<std::string>());
    return out;
}

Result unauthorized() { return Result::fail("unauthorized", "Sign in first"); }

}  // namespace

void ClientImpl::registerPatronOps() {
    define("account", [this](const json&) {
        if (!signedIn()) return Result::fail("unauthorized", "Sign in to see your account");
        warm(patronPaths(), {"v1/agencies/" + agencyId(), agencyPath("configuration")});
        json acc, quotas, loans = json::array(), resv = json::array();
        Result r = backend->account(acc, quotas);
        if (!r.ok) return r;
        patronList("loans", loans);
        patronList("reservations", resv);
        std::string name = str(acc, "name");
        if (name.empty()) name = str(session, "name");
        json out{{"id", str(session, "id")}, {"name", name}, {"card", str(session, "card")}, {"agencyId", agencyId()},
                 {"loans", loans.size()}, {"reservations", resv.size()}};
        std::vector<std::string> favs;
        if (backend->favoriteIds(favs).ok) out["favorites"] = favs.size();
        json ag;
        if (get("v1/agencies/" + agencyId(), {}, ag).ok) out["agencyName"] = str(obj(ag, "data"), "name");
        json qs = json::array();
        for (const char* kind : {"ebook", "audiobook"}) {
            int64_t total = num(obj(quotas, "totalLoanQuotas"), kind, 0);
            int64_t left = num(obj(quotas, "remainingLoanQuotas"), kind, 0);
            qs.push_back({{"kind", kind}, {"used", total - left}, {"max", total}});
        }
        out["quotas"] = qs;
        out["reservationMax"] = num(obj(quotas, "totalReservationQuotas"), "ebook", 0);
        out["loanDays"] = backend->loanDays();
        // Always-available titles have their own cap.
        int blueUsed = 0;
        for (const auto& l : loans)
            if (flag(field(l, "record"), "blueTitle")) ++blueUsed;
        out["blueUsed"] = blueUsed;
        out["blueMax"] = kBlueMax;
        // Contact details and whether reminders go to them.
        const json email = field(acc, "email");
        if (email.is_object())
            out["email"] = {{"address", str(email, "emailAddress")}, {"notify", flag(email, "receiveNotification")}};
        const json phone = field(acc, "phoneNumber");
        if (phone.is_object())
            out["phone"] = {{"number", str(phone, "phoneNumber")}, {"notify", flag(phone, "receiveNotification")}};
        // Unpaid fees and unread messages, for banners and badges.
        Result fees = run("fees", json::object());
        double owed = 0;
        if (fees.ok) for (const auto& f : fees.data) owed += real(f, "amount", 0.0);
        out["feesOutstanding"] = owed;
        Result msgs = run("messages", json::object());
        int unread = 0;
        if (msgs.ok) for (const auto& m : msgs.data) if (!flag(m, "seen")) ++unread;
        out["unreadMessages"] = unread;
        json cfgRaw;
        if (get(agencyPath("configuration"), {}, cfgRaw).ok)
            out["pinLength"] = num(obj(obj(cfgRaw, "data"), "pincodeRules"), "pinLength", 4);
        return Result::success(out);
    });

    define("loans", [this](const json&) { return patronLoans(); });

    define("reservations", [this](const json&) {
        json raw;
        Result r = patronList("reservations", raw);
        if (!r.ok) return r;
        json out = json::array();
        for (const auto& x : raw) out.push_back(reservation(x));
        return Result::success(out);
    });

    define("favorites", [this](const json&) {
        if (!signedIn()) return Result::fail("unauthorized", "Sign in to see your list");
        json out;
        Result r = backend->favorites(out);
        if (!r.ok) return r;
        return Result::success(out);
    });

    define("borrow", [this](const json& a) {
        if (!signedIn()) return Result::fail("unauthorized", "Sign in to borrow");
        return backend->borrow(a);
    });

    define("return", [this](const json& a) {
        if (!signedIn()) return unauthorized();
        return backend->giveBack(strArg(a, "loanId"));
    });

    define("reserve", [this](const json& a) {
        if (!signedIn()) return Result::fail("unauthorized", "Sign in to reserve");
        return backend->reserve(a);
    });

    define("cancel_reservation", [this](const json& a) {
        if (!signedIn()) return unauthorized();
        return backend->cancelReservation(strArg(a, "reservationId"));
    });

    define("favorite", [this](const json& a) {
        if (!signedIn()) return unauthorized();
        return backend->setFavorite(strArg(a, "id"), flagOr(a, "on", true));
    });

    // The library's messages to the patron, newest first.
    define("messages", [this](const json&) {
        if (!signedIn()) return Result::fail("unauthorized", "Sign in to see messages from the library");
        json list;
        Result r = backend->messages(list);
        if (!r.ok) return r;
        json out = json::array();
        for (const auto& m : list)
            out.push_back({{"id", str(m, "id")}, {"title", str(m, "title")}, {"body", str(m, "body")},
                           {"created", parseTime(str(m, "created"))}, {"seen", flag(m, "seen")},
                           {"contentPath", str(m, "contentPath")}});
        std::sort(out.begin(), out.end(), [](const json& x, const json& y) {
            return x["created"].get<int64_t>() > y["created"].get<int64_t>();
        });
        return Result::success(out);
    });

    define("message_seen", [this](const json& a) {
        if (!signedIn()) return unauthorized();
        return backend->markSeen(strArg(a, "id"));
    });

    define("delete_messages", [this](const json& a) {
        if (!signedIn()) return unauthorized();
        return backend->deleteMessages(stringList(a, "ids"));
    });

    // Unpaid fees: [{id, amount (DKK), reason, created, due}].
    define("fees", [this](const json&) {
        if (!signedIn()) return unauthorized();
        json list;
        Result r = backend->fees(list);
        if (!r.ok) return r;
        json out = json::array();
        for (const auto& f : list) {
            json fee{{"id", str(f, "feeId")}, {"amount", real(f, "amountInDKK", 0.0)}, {"reason", str(f, "reason")},
                     {"created", parseTime(str(f, "createdAt"))}};
            if (!str(f, "dueDate").empty()) fee["due"] = parseTime(str(f, "dueDate"));
            out.push_back(fee);
        }
        return Result::success(out);
    });

    // Renew one or more loans: { loanIds = {...} } -> [Loan] with renewed dates.
    define("renew", [this](const json& a) {
        if (!signedIn()) return unauthorized();
        std::vector<std::string> ids = stringList(a, "loanIds");
        if (!strArg(a, "loanId").empty()) ids.push_back(strArg(a, "loanId"));
        if (ids.empty()) return Result::fail("rejected", "No loan given");
        return backend->renew(ids);
    });

    // A reservation that is ready becomes a loan.
    define("convert_reservation", [this](const json& a) {
        if (!signedIn()) return unauthorized();
        return backend->convertReservation(strArg(a, "reservationId"), strArg(a, "claimId"));
    });

    // Contact details and reminders: { email = "...", emailNotify = true,
    // phone = "...", phoneNotify = false }. An empty string removes one.
    define("update_contact", [this](const json& a) {
        if (!signedIn()) return unauthorized();
        Result r = backend->updateContact(a);
        if (!r.ok) return r;
        return run("account", json::object());
    });

    // Change the library PIN: { old = "1234", new = "5678" }.
    define("change_pin", [this](const json& a) {
        if (!signedIn()) return unauthorized();
        std::string oldPin = strArg(a, "old"), newPin = strArg(a, "new");
        if (oldPin.empty() || newPin.empty()) return Result::fail("rejected", "Enter your current and new PIN");
        if (newPin.find_first_not_of("0123456789") != std::string::npos)
            return Result::fail("rejected", "The PIN can only contain digits");
        return backend->changePin(oldPin, newPin);
    });
}

}  // namespace biblo::detail
