// Client: construction, the operation registry and the public entry points.
// The operations themselves are in session.cpp, catalogue.cpp, patron.cpp.
#include <algorithm>
#include <chrono>
#include <random>
#include <stdexcept>

#include "client_access.h"
#include "impl.h"
#include "normalize.h"
#ifdef BIBLO_LOAN_READER
#include <openssl/crypto.h>
#endif

namespace biblo {

const char* version() {
#ifdef BIBLO_VERSION
    return BIBLO_VERSION;
#else
    return "dev";
#endif
}

namespace detail {

int64_t now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// std::random_device reads getrandom/urandom on Linux; there is no shared
// generator state.
std::string randomHex(size_t n) {
    static const char* hex = "0123456789abcdef";
    std::random_device rd;
    std::string s;
    while (s.size() < n) {
        uint32_t v = rd();
        for (int i = 0; i < 8 && s.size() < n; ++i, v >>= 4) s.push_back(hex[v & 15]);
    }
    return s;
}

int intArg(const json& args, const char* key, int dflt) {
    const json& v = field(args, key);
    if (v.is_number()) {
        double d = v.get<double>();
        if (!(d > -1e9 && d < 1e9)) return dflt;  // also NaN
        return static_cast<int>(d);
    }
    if (v.is_string()) {
        try { return std::stoi(v.get<std::string>()); } catch (...) {}
    }
    return dflt;
}

std::string strArg(const json& args, const char* key) { return str(args, key); }

ClientImpl::ClientImpl(Config c) : cfg(std::move(c)), mock(cfg.mockDir, cfg.stateDir) {
    http.baseUrl = cfg.baseUrl;
    http.caBundle = cfg.caBundle;
    http.userAgent = cfg.userAgent.empty() ? std::string("dk-library-reader/") + version() : cfg.userAgent;
    transport = [this](const HttpRequest& req) { return send(http, req); };
    downloader = [this](const std::string& url, std::string& body) { return download(http, url, body, progress); };
    backend = mockAccount() ? makeDemoBackend(*this) : makeLiveBackend(*this);
    installationId = stateSecret("installation-id", 32);
    cardKey = stateSecret("card-key", 64);
    loadSession();
    pruneDiskCopies();

    registerSessionOps();
    registerCatalogueOps();
    registerPatronOps();
    registerReaderOps();

    // Who to ask for help: Det Digitale Folkebibliotek's support.
    define("help", [](const json&) {
        return Result::success({{"title", "Help with Biblo"},
                                {"text", "Problems or questions about Biblo? Det Digitale Folkebibliotek's support answers them."},
                                {"url", "https://detdigitalefolkebibliotek.atlassian.net/servicedesk/customer/portal/210"},
                                {"status", "https://www.was.digst.dk/app-mit-biblo"}});
    });
    define("mock_reset", [this](const json&) {
        mock.reset();
        return Result::success(json::object());
    });

    // Patron operations take an optional `account` (an id from "accounts");
    // without one they act as the active account. Loans and reservations
    // default to everyone's, each item tagged with its account, which is
    // what a shared device shows.
    for (const char* name : {"account", "favorites", "borrow", "return", "reserve", "cancel_reservation", "favorite",
                             "mock_reset", "messages", "message_seen", "delete_messages", "fees", "renew",
                             "convert_reservation", "update_contact", "change_pin", "read_loan",
                             "open_offline_loan", "delete_offline_loan"}) {
        Operation inner = ops.at(name);
        ops[name] = [this, inner](const json& a) { return asAccount(strArg(a, "account"), [&]() { return inner(a); }); };
    }
    for (const char* name : {"loans", "reservations"}) {
        Operation inner = ops.at(name);
        bool sortByDue = std::string(name) == "loans";
        ops[name] = [this, inner, sortByDue](const json& a) {
            // My Loans shows loans, reservations and the account together.
            Result r = forAccounts(a, [&]() {
                warm(patronPaths());
                return inner(a);
            });
            if (r.ok && sortByDue)
                std::sort(r.data.begin(), r.data.end(), [](const json& x, const json& y) {
                    return x["dueDate"].get<int64_t>() < y["dueDate"].get<int64_t>();
                });
            return r;
        };
    }
}

// Every operation must be documented in operations.cpp; this keeps
// docs/operations.md, Client::operations() and the code in step.
void ClientImpl::define(const std::string& name, Operation fn) {
    bool documented = false;
    for (const auto& info : operationInfo()) documented |= info.name == name;
    if (!documented) throw std::logic_error("operation " + name + " is not in operationInfo()");
    ops[name] = std::move(fn);
}

}  // namespace detail

Client::Client(Config cfg) : impl_(std::make_unique<detail::ClientImpl>(std::move(cfg))) {}
Client::~Client() = default;

Result Client::call(const std::string& name, const json& args) {
    auto it = impl_->ops.find(name);
    if (it == impl_->ops.end()) return Result::fail("unknown_operation", "No operation named " + name);
    try {
        impl_->syncSession();
        return it->second(args.is_object() ? args : json::object());
    } catch (const std::exception& e) {
        return Result::fail("internal", e.what());
    }
}

std::vector<std::string> Client::operations() const {
    std::vector<std::string> out;
    for (const auto& info : operationInfo())
        if (impl_->ops.count(info.name)) out.push_back(info.name);
    return out;
}

bool Client::loanEpub(const std::string& reader, std::string& bytes) {
    return loanEpub(reader, bytes, false);
}

bool Client::loanEpub(const std::string& reader, std::string& bytes, bool flowFixedLayout) {
#ifdef BIBLO_LOAN_READER
    try {
        const json args = {{"reader", reader}};
        impl_->syncSession();
        if (impl_->readerActive(args) && impl_->reader->renderEpub(bytes, flowFixedLayout) &&
            impl_->readerActive(args)) return true;
    } catch (const std::exception&) {
        // Malformed content or a failed allocation must not escape the reader.
    }
    if (!bytes.empty()) OPENSSL_cleanse(bytes.data(), bytes.size());
#else
    (void)reader;
    (void)flowFixedLayout;
#endif
    bytes.clear();
    return false;
}

bool Client::loanResource(const std::string& reader, const std::string& path,
                          std::string& bytes, std::string& mediaType) {
#ifdef BIBLO_LOAN_READER
    const json args = {{"reader", reader}};
    try {
        impl_->syncSession();
        if (impl_->readerActive(args) && impl_->reader->resource(path, bytes, mediaType) &&
            impl_->readerActive(args)) return true;
    } catch (const std::exception&) {
        // Malformed resources must not escape the reader boundary.
    }
    if (!bytes.empty()) OPENSSL_cleanse(bytes.data(), bytes.size());
#else
    (void)reader;
    (void)path;
#endif
    bytes.clear();
    mediaType.clear();
    return false;
}

bool Client::signedIn() const { return impl_->signedIn(); }

void Client::setProgress(Progress fn) { impl_->progress = std::move(fn); }

void detail::ClientAccess::setTransport(Client& c, Transport t) { c.impl_->transport = std::move(t); }

void detail::ClientAccess::setDownloader(Client& c, std::function<std::string(const std::string&, std::string&)> d) {
    c.impl_->downloader = std::move(d);
}

std::vector<std::string> detail::ClientAccess::registered(const Client& c) {
    std::vector<std::string> out;
    for (const auto& [name, fn] : c.impl_->ops) out.push_back(name);
    return out;
}

}  // namespace biblo
