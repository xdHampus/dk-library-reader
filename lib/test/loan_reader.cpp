#ifdef BIBLO_LOAN_READER
#include "support.h"
#include "../src/loan_reader.h"
#include "../src/loan_cache.h"

#include <openssl/evp.h>
#include <zip.h>
#include <zlib.h>

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>

namespace {

const std::string chapter = "<!DOCTYPE html><html xmlns='http://www.w3.org/1999/xhtml'>"
    "<body>Loan fixture<script>Ignored content</script></body></html>";
const std::string key(32, 'K');
const std::string iv(16, 'I');
const char* mime = "application/epub+zip";
const char* encryptionFile = "META-INF/encryption.xml";
const char* chapterFile = "OPS/My Chapter.xhtml";

void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

void add(zip_t* archive, const char* name, const std::string& bytes) {
    void* storage = std::malloc(bytes.size());
    check(storage != nullptr, "allocate fixture entry");
    std::copy(bytes.begin(), bytes.end(), static_cast<char*>(storage));
    auto* source = zip_source_buffer(archive, storage, bytes.size(), 1);
    check(source != nullptr, "create fixture entry");
    const auto index = zip_file_add(archive, name, source, 0);
    check(index >= 0, "add fixture entry");
    check(zip_set_file_compression(archive, index, ZIP_CM_STORE, 0) == 0, "store fixture entry");
}

std::string encrypted(bool explicitIv) {
    z_stream stream{};
    check(deflateInit2(&stream, 6, Z_DEFLATED, explicitIv ? MAX_WBITS : -MAX_WBITS, 8, Z_DEFAULT_STRATEGY)
        == Z_OK, "initialize fixture compression");
    std::string bytes(1024, '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(chapter.data()));
    stream.avail_in = chapter.size();
    stream.next_out = reinterpret_cast<Bytef*>(bytes.data());
    stream.avail_out = bytes.size();
    const int compressed = deflate(&stream, Z_FINISH);
    deflateEnd(&stream);
    check(compressed == Z_STREAM_END, "compress fixture resource");
    bytes.resize(stream.total_out);
    if (explicitIv) bytes.resize((bytes.size() + 15) / 16 * 16, '\0');
    std::string result(bytes.size() + 16, '\0');
    int prefix = 0, tail = 0;
    auto* ctx = EVP_CIPHER_CTX_new();
    auto asBytes = [](const std::string& str) { return reinterpret_cast<const unsigned char*>(str.data()); };
    const bool ok = ctx && EVP_EncryptInit_ex(ctx, EVP_aes_256_cbc(), nullptr, asBytes(key), asBytes(iv)) &&
        EVP_CIPHER_CTX_set_padding(ctx, !explicitIv) &&
        EVP_EncryptUpdate(ctx, reinterpret_cast<unsigned char*>(result.data()), &prefix, asBytes(bytes), bytes.size()) &&
        EVP_EncryptFinal_ex(ctx, reinterpret_cast<unsigned char*>(result.data() + prefix), &tail);
    EVP_CIPHER_CTX_free(ctx);
    check(ok, "encrypt fixture resource");
    result.resize(prefix + tail);
    return explicitIv ? result : iv + result;
}

void fixture(const std::string& path, bool explicitIv, bool font, bool unsupported = false, bool fixed = false) {
    auto* archive = zip_open(path.c_str(), ZIP_CREATE | ZIP_EXCL, nullptr);
    check(archive != nullptr, "create fixture EPUB");
    // Some provider EPUBs put another entry ahead of the mimetype.
    if (!font) add(archive, "mimetype", mime);
    add(archive, "META-INF/container.xml", R"(<container><rootfiles><rootfile full-path="OPS/book.opf"/></rootfiles></container>)");
    if (font) add(archive, "mimetype", mime);
    std::string opf = "<package>";
    if (fixed) opf += R"(<metadata><meta property="rendition:layout">pre-paginated</meta></metadata>)";
    opf += R"(<manifest><item id="chapter" href="My%20Chapter.xhtml" media-type="application/xhtml+xml"/>)";
    if (fixed) {
        opf += R"(<item id="page" href="page.xhtml" media-type="application/xhtml+xml"/>)";
        add(archive, "OPS/page.xhtml", R"(<html xmlns="http://www.w3.org/1999/xhtml"
            xmlns:epub="http://www.idpf.org/2007/ops">
            <head><link rel="stylesheet" href="fixed.css"/><style>img { position: absolute; }</style></head>
            <body><img src="art.jpg" style="position:absolute"/><span epub:type="pagebreak">12</span></body>
            </html>)");
    }
    opf += R"(</manifest><spine><itemref idref="chapter"/>)";
    if (fixed) opf += R"(<itemref idref="page"/>)";
    add(archive, "OPS/book.opf", opf + "</spine></package>");
    add(archive, chapterFile, encrypted(explicitIv));
    std::string manifest = R"(<encryption xmlns="urn:oasis:names:tc:opendocument:xmlns:container"
        xmlns:e="http://www.w3.org/2001/04/xmlenc#" xmlns:c="http://www.idpf.org/2016/encryption#compression">
        <e:EncryptedData><e:EncryptionMethod Algorithm=")";
    manifest += unsupported ? "unknown" : "http://www.w3.org/2001/04/xmlenc#aes256-cbc";
    manifest += R"("/><e:CipherData><e:CipherReference URI="OPS/My%20Chapter.xhtml"/></e:CipherData>
        <e:EncryptionProperties><e:EncryptionProperty><c:Compression Method="8" OriginalLength=")" +
        std::to_string(chapter.size()) + R"("/></e:EncryptionProperty></e:EncryptionProperties></e:EncryptedData>)";
    if (font) {
        add(archive, "OPS/font.otf", "font bytes");
        manifest += R"(<e:EncryptedData><e:EncryptionMethod Algorithm="http://www.idpf.org/2008/embedding"/>
          <e:CipherData><e:CipherReference URI="OPS/font.otf"/></e:CipherData></e:EncryptedData>)";
    }
    add(archive, encryptionFile, manifest + "</encryption>");
    check(zip_close(archive) == 0, "close fixture EPUB");
}

std::string readFixture(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void verify(const std::string& input, bool explicitIv, bool font) {
    fixture(input, explicitIv, font);
    const auto bytes = readFixture(input);
    auto reader = biblo::detail::LoanReader::open(bytes, key, explicitIv ? iv : "");
    check(reader && reader->sections() == 1, "open protected loan");
    auto page = reader->section(0);
    check(page.ok && page.data.value("text", "") == "Loan fixture", "render protected chapter text");
    std::string resource, media;
    check(reader->packagePath() == "OPS/book.opf", "identify the EPUB package");
    check(reader->resource("OPS/My%20Chapter.xhtml", resource, media) && resource == chapter &&
          media == "application/xhtml+xml", "supply a protected chapter to the EPUB engine");
    check(!reader->resource(encryptionFile, resource, media), "keep the encryption manifest private");
    check(!reader->resource("../../OPS/book.opf", resource, media), "reject archive traversal");
    check(!reader->section(1).ok, "reject section out of bounds");
    std::string rendered;
    check(reader->renderEpub(rendered), "rebuild protected EPUB for the native renderer");
    auto* source = zip_source_buffer_create(rendered.data(), rendered.size(), 0, nullptr);
    check(source != nullptr, "make in-memory renderer source");
    auto* epub = zip_open_from_source(source, ZIP_RDONLY | ZIP_CHECKCONS, nullptr);
    if (!epub) zip_source_free(source);
    check(epub != nullptr, "open rebuilt EPUB");
    CHECK((zip_name_locate(epub, encryptionFile, 0) >= 0) == font);
    auto* resourceFile = zip_fopen(epub, chapterFile, 0);
    REQUIRE(resourceFile != nullptr);
    std::string chapterBytes(chapter.size(), '\0');
    CHECK(zip_fread(resourceFile, chapterBytes.data(), chapterBytes.size()) ==
          static_cast<zip_int64_t>(chapter.size()));
    CHECK(chapterBytes == chapter);
    zip_fclose(resourceFile);
    zip_discard(epub);
    check(readFixture(input) == bytes, "leave encrypted archive unchanged");
    std::filesystem::remove(input);
}

void verifyCache(const std::string& dir, const std::string& input) {
    using namespace biblo::detail;
    const auto bytes = readFixture(input);
    const auto path = dir + "/protected-loan-cache";
    check(saveLoanCache(dir, "checkout-a", key, bytes, 1000), "write sealed cache");
    const auto sealed = readFixture(path);
    check(sealed != bytes && sealed.find("application/epub+zip") == std::string::npos, "seal the entire archive");
    check(readLoanCache(dir, "checkout-a", key, 999) == bytes, "restore archive");
    check(readLoanCache(dir, "checkout-b", key, 999).empty(), "reject a different checkout");
    check(readLoanCache(dir, "checkout-a", std::string(32, 'Z'), 999).empty(), "reject a different book key");
    check(readLoanCache(dir, "checkout-a", key, 1000).empty(), "reject expired cache");
    {
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(-1, std::ios::end);
        file.put(sealed.back() ^ 1);
    }
    check(readLoanCache(dir, "checkout-a", key, 999).empty(), "reject tampering");
    check(saveLoanCache(dir, "checkout-a", key, bytes, 1000), "replace corrupted cache");
    check(readFixture(path) != sealed, "use a fresh encryption nonce");
    pruneLoanCache(dir, 1000);
    check(!std::filesystem::exists(path), "prune expired cache");
    check(saveLoanCache(dir, "checkout-a", key, bytes, 1500), "repopulate cache");
    clearLoanCache(dir);
    check(!std::filesystem::exists(path), "clear cache");
}

void verifyOffline(const std::string& dir, const std::string& input) {
    using namespace biblo::detail;
    const std::string secret(32, 'S');
    auto reader = LoanReader::open(readFixture(input), key, iv);
    const biblo::json grant{{"loanId", "synthetic"}, {"account", "account-a"}, {"checkedAt", 2000}, {"until", 3000}};
    check(reader && reader->saveOffline(dir, secret, grant), "save encrypted offline loan");
    check(hasOfflineCache(dir), "report offline download");
    reader.reset();
    check(!loadOfflineLoan(dir, std::string(32, 'Z')), "reject wrong offline key");
    auto offline = loadOfflineLoan(dir, secret);
    check(offline && offline->metadata == grant, "restore offline grant");
    check(offlineLoanUsable(offline->metadata, 2999), "permit unopened loan during grant");
    reader = LoanReader::resumeOffline(*offline);
    check(reader && reader->section(0).data.value("text", "") == "Loan fixture", "read after offline reopen");
    check(!offlineLoanUsable(grant, 3000) && hasOfflineCache(dir), "lock at expiry without deleting");
    auto renewed = grant;
    renewed["checkedAt"] = 3100;
    renewed["until"] = 4000;
    renewed["lastOpenedAt"] = 3200;
    std::string stagedDir;
    {
        OfflineCacheStage stage(dir);
        stagedDir = stage.directory();
        REQUIRE(reader->saveOffline(stagedDir, secret, renewed));
        auto old = loadOfflineLoan(dir, secret);
        REQUIRE(old);
        CHECK(old->metadata == grant);
        REQUIRE(stage.publish(dir));
    }
    CHECK_FALSE(std::filesystem::exists(stagedDir));
    {
        OfflineCacheStage abandoned(dir);
        REQUIRE(reader->saveOffline(abandoned.directory(), secret, grant));
        stagedDir = abandoned.directory();
    }
    CHECK_FALSE(std::filesystem::exists(stagedDir));
    offline = loadOfflineLoan(dir, secret);
    check(offline && !offlineLoanUsable(offline->metadata, 3199) && offlineLoanUsable(offline->metadata, 3200),
        "reject a clock older than the persisted floor");
    clearOfflineCache(dir);
    check(!hasOfflineCache(dir), "remove offline loan");
}

void verifyClientOffline(const std::string& dir, const std::string& input) {
    using namespace biblo::detail;
    const auto keyRoot = dir + "/keys";
    const auto ownerKeyDir = loanAccountDirectory(keyRoot, "owner");
    const auto ownerCacheDir = loanAccountDirectory(dir, "owner");
    const auto secret = offlineAccountKey(ownerKeyDir, true);
    check(secret.size() == 32 && offlineAccountKey(ownerKeyDir, false) == secret, "persist account key");
    const auto otherKey = offlineAccountKey(loanAccountDirectory(keyRoot, "other"), true);
    check(otherKey.size() == 32 && otherKey != secret, "isolate account keys");
    const std::int64_t now = std::time(nullptr);
    const biblo::json account{{"id", "owner"}, {"agencyId", "746100"}, {"accessToken", "fixture"}};
    const biblo::json other{{"id", "other"}, {"agencyId", "746100"}, {"accessToken", "fixture"}};
    const biblo::json state{{"accounts", biblo::json::array({account, other})}, {"active", "owner"}};
    std::ofstream(dir + "/accounts.json") << state.dump();
    auto reader = LoanReader::open(readFixture(input), key, iv);
    biblo::json grant{{"loanId", "fixture"}, {"account", "owner"}, {"title", "Synthetic book"},
                     {"checkedAt", now - 60}, {"until", now + 60}};
    check(reader && reader->saveOffline(ownerCacheDir, secret, grant), "seed saved book");
    const auto firstDir = offlineLoanDirectory(ownerCacheDir, "fixture");
    const auto secondDir = offlineLoanDirectory(ownerCacheDir, "other-loan");
    auto secondGrant = grant;
    secondGrant["loanId"] = "other-loan";
    check(reader->saveOffline(secondDir, secret, secondGrant), "seed second saved book");
    biblo::Config cfg;
    cfg.baseUrl = "http://127.0.0.1:1";
    cfg.stateDir = dir;
    cfg.loanCacheDir = dir;
    setenv("BIBLO_LOAN_KEY_DIR", keyRoot.c_str(), 1);
    // An empty value disables the app key compiled in from lib/WDB_API_KEY, so
    // this still exercises the "reader connection isn't configured" gate.
    setenv("BIBLO_WDB_API_KEY", "", 1);
    fake::Server server;
    server.on("GET v1/agencies/746100/account/loans", [](const auto&) { return fake::unreachable(); });
    biblo::Client client(cfg);
    server.attach(client);
    const biblo::json args{{"loanId", "fixture"}};
    CHECK(client.call("read_loan", {{"loanId", "fixture"}}).error ==
          "The Biblo reader connection isn't configured");
    CHECK(server.log.empty());
    auto opened = client.call("open_offline_loan", args);
    check(opened.ok, "open through app API with no usable network");
    CHECK_FALSE(hasOfflineCache(ownerCacheDir));
    CHECK(hasOfflineCache(firstDir));
    CHECK(hasOfflineCache(secondDir));
    const auto offline = client.call("loans", {{"account", "owner"}});
    REQUIRE(offline.ok);
    REQUIRE(offline.data.size() == 2);
    CHECK(offline.data[0].value("saved", false));
    CHECK(client.call("delete_offline_loan", {{"loanId", "other-loan"}, {"account", "owner"}}).ok);
    CHECK_FALSE(hasOfflineCache(secondDir));
    CHECK(hasOfflineCache(firstDir));
    const auto session = opened.data.value("reader", "");
    const auto page = client.call("loan_reader_section", {{"reader", session}, {"section", 0}});
    check(page.ok && page.data.value("text", "") == "Loan fixture", "render through app API");
    std::string resource, media;
    check(!client.loanResource("other session", "OPS/My%20Chapter.xhtml", resource, media),
          "reject a resource outside the active reader");
    check(client.loanResource(session, "OPS/My%20Chapter.xhtml", resource, media) &&
          resource == chapter, "authorize a resource for the active reader");

    std::string epub;
    CHECK_FALSE(client.loanEpub("other session", epub));
    CHECK(client.loanEpub(session, epub));
    CHECK_FALSE(epub.empty());
    client.call("close_loan_reader", {{"reader", session}});
    CHECK_FALSE(client.loanEpub(session, epub));
    CHECK(epub.empty());
    check(client.call("switch_account", {{"id", "other"}}).ok, "switch to second account");
    check(!client.call("offline_loan_available", {}).data.value("available", true) &&
        !client.call("open_offline_loan", args).ok, "second account can't see or open the first account's book");
    check(client.call("switch_account", {{"id", "owner"}}).ok, "switch back to owner");
    grant["until"] = now - 1;
    check(reader->saveOffline(firstDir, secret, grant), "seed expired book");
    check(client.call("open_offline_loan", args).code == "reader_recheck" && hasOfflineCache(firstDir),
        "require an online check without deleting the download");
    auto recheck = args;
    recheck["recheck"] = true;
    setenv("BIBLO_WDB_API_KEY", "fixture", 1);
    const auto beforeChecks = server.count("GET v1/agencies/746100/account/loans");
    CHECK(client.call("read_loan", {{"loanId", "fixture"}}).code == "network");
    CHECK(client.call("open_offline_loan", recheck).code == "network");
    CHECK(server.count("GET v1/agencies/746100/account/loans") == beforeChecks + 2);
    CHECK(hasOfflineCache(firstDir));
    server.on("GET v1/agencies/746100/account/loans", biblo::json{{"data", biblo::json::array()}});
    CHECK(client.call("loans", {{"account", "owner"}}).ok);
    CHECK_FALSE(hasOfflineCache(firstDir));
    CHECK(reader->saveOffline(secondDir, secret, secondGrant));
    check(client.call("logout", {{"account", "owner"}}).ok && !hasOfflineCache(secondDir) &&
        offlineAccountKey(ownerKeyDir, false).empty(), "sign out removes offline book and key");
    check(offlineAccountKey(loanAccountDirectory(keyRoot, "other"), false) == otherKey,
        "sign out leaves the other account key alone");
}

}  // namespace

TEST_CASE("embedded rendering flows fixed-layout spine without changing other renderers") {
    fake::TempDir temp;
    const auto epub = temp.path + "/fixed.epub";
    fixture(epub, true, false, false, true);
    auto reader = biblo::detail::LoanReader::open(readFixture(epub), key, iv);
    REQUIRE(reader);

    const auto checkRender = [&](bool flow) {
        std::string rendered;
        REQUIRE(reader->renderEpub(rendered, flow));
        auto* source = zip_source_buffer_create(rendered.data(), rendered.size(), 0, nullptr);
        REQUIRE(source);
        auto* zip = zip_open_from_source(source, ZIP_RDONLY, nullptr);
        if (!zip) zip_source_free(source);
        REQUIRE(zip);
        const auto entry = [&](const char* name) {
            char buf[2048]{};
            auto* file = zip_fopen(zip, name, 0);
            REQUIRE(file);
            const auto size = zip_fread(file, buf, sizeof buf);
            zip_fclose(file);
            REQUIRE(size > 0);
            return std::string(buf, size);
        };
        const auto opf = entry("OPS/book.opf");
        const auto page = entry("OPS/page.xhtml");
        if (flow) {
            CHECK(opf.find("pre-paginated") == std::string::npos);
            CHECK(page.find("absolute") == std::string::npos);
            CHECK(page.find("fixed.css") == std::string::npos);
            CHECK(page.find("pagebreak") == std::string::npos);
            CHECK(page.find("art.jpg") != std::string::npos);
            CHECK(entry(chapterFile).find("Loan fixture") != std::string::npos);
        } else {
            CHECK(opf.find("pre-paginated") != std::string::npos);
            CHECK(page.find("absolute") != std::string::npos);
            CHECK(page.find("pagebreak") != std::string::npos);
            CHECK(entry(chapterFile) == chapter);
        }
        zip_discard(zip);
    };
    checkRender(false);
    checkRender(true);
}

TEST_CASE("protected EPUB resources, offline cache, and account isolation") {
    fake::TempDir temp;
    const auto input = temp.path + "/download";
    struct RestoreEnvironment {
        std::map<std::string, std::optional<std::string>> values;
        RestoreEnvironment() {
            for (const auto* name : {"BIBLO_WDB_API_KEY", "BIBLO_LOAN_KEY_DIR"}) {
                const auto* value = std::getenv(name);
                values.emplace(name, value ? std::optional<std::string>(value) : std::nullopt);
            }
        }
        ~RestoreEnvironment() {
            for (const auto& [name, value] : values) {
                if (value) setenv(name.c_str(), value->c_str(), 1);
                else unsetenv(name.c_str());
            }
        }
    } restore;
    verify(input, false, false);
    verify(input, true, true);
    fixture(input, true, false);
    verifyCache(temp.path, input);
    verifyOffline(temp.path, input);
    verifyClientOffline(temp.path, input);
    auto wrong = biblo::detail::LoanReader::open(readFixture(input), std::string(32, 'Z'), iv);
    check(wrong && !wrong->section(0).ok, "reject wrong key");
    std::filesystem::remove(input);
    fixture(input, true, false, true);
    check(!biblo::detail::LoanReader::open(readFixture(input), key, iv), "reject unsupported protection");
}

TEST_CASE("a refused e-book download says why") {
    using biblo::detail::refusalReason;
    CHECK(refusalReason({403, R"({"error":{"message":"Not\nallowed","status":"PERMISSION_DENIED"}})", ""}) ==
          "HTTP 403, PERMISSION_DENIED, Not allowed");
    CHECK(refusalReason({403, "<html>Forbidden</html>", ""}) == "HTTP 403");
    CHECK(refusalReason({403, R"({"error":"denied"})", ""}) == "HTTP 403");
    CHECK(refusalReason({200, R"({"result":{}})", ""}) == "HTTP 200");
    CHECK(refusalReason({0, "", "Timeout was reached"}) == "Timeout was reached");
    CHECK(refusalReason({0, "", ""}) == "no answer");
    // Cut between characters, never inside one.
    const biblo::json longError{{"error", {{"message", std::string(199, 'a') + "\u00e6\u00e6"}}}};
    CHECK(refusalReason({500, longError.dump(), ""}) == "HTTP 500, " + std::string(199, 'a') + "...");
}
#endif
