#include "loan_reader.h"
#include "loan_cache.h"
#include "normalize.h"

#include <libxml/parser.h>
#include <libxml/uri.h>
#include <openssl/evp.h>
#include <openssl/crypto.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <zip.h>
#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <list>
#include <memory>
#include <set>

namespace biblo::detail {
namespace {

constexpr size_t maxChapter = 2 * 1024 * 1024;
constexpr size_t maxResource = 12 * 1024 * 1024;
constexpr char xmlenc[] = "http://www.w3.org/2001/04/xmlenc#";
constexpr char encryptionPath[] = "META-INF/encryption.xml";
constexpr char firebaseProject[] = "biblio-prod-dk";

template<class T, auto Free>
using Owned = std::unique_ptr<T, decltype(Free)>;

std::string base64(const std::string& plain) {
    if (plain.empty()) return {};
    std::string encoded(4 * ((plain.size() + 2) / 3) + 1, '\0');
    int size = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(encoded.data()),
                               reinterpret_cast<const unsigned char*>(plain.data()), plain.size());
    if (size <= 0) return {};
    encoded.resize(size);
    return encoded;
}

std::string unbase64(std::string encoded) {
    if (encoded.empty() || encoded.size() > 4096 || encoded.size() % 4 == 1) return {};
    while (encoded.size() % 4) encoded.push_back('=');
    std::string decoded(3 * encoded.size() / 4, '\0');
    int size = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(decoded.data()),
                               reinterpret_cast<const unsigned char*>(encoded.data()), encoded.size());
    if (size < 0) return {};
    if (encoded.back() == '=') --size;
    if (encoded[encoded.size() - 2] == '=') --size;
    decoded.resize(size);
    return decoded;
}

std::string firebaseUserId(const std::string& token) {
    // Custom-token sign-in returns a Firebase ID token with the UID in its subject.
    // Use it to scope our lookup. Firestore authenticates the bearer independently.
    const auto first = token.find('.');
    if (first == std::string::npos || first == 0) return {};
    const auto second = token.find('.', first + 1);
    if (second == std::string::npos || second + 1 == token.size()) return {};
    auto payload = token.substr(first + 1, second - first - 1);
    std::replace(payload.begin(), payload.end(), '-', '+');
    std::replace(payload.begin(), payload.end(), '_', '/');
    const auto uid = str(json::parse(unbase64(std::move(payload)), nullptr, false), "sub");
    return uid.size() <= 128 ? uid : std::string{};
}

std::string unhex(const std::string& text) {
    if (text.size() != 32 && text.size() != 48 && text.size() != 64) return {};
    auto digit = [](char ch) {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    std::string decoded;
    for (size_t index = 0; index < text.size(); index += 2) {
        const int high = digit(text[index]), low = digit(text[index + 1]);
        if (high < 0 || low < 0) return {};
        decoded.push_back(static_cast<char>(16 * high + low));
    }
    return decoded;
}

std::string wrapPublicKey(EVP_PKEY* key) {
    const int size = i2d_PUBKEY(key, nullptr);
    if (size <= 0) return {};
    std::string der(size, '\0');
    auto* bytes = reinterpret_cast<unsigned char*>(der.data());
    return i2d_PUBKEY(key, &bytes) == size ? base64(der) : std::string{};
}

std::string unwrapKey(EVP_PKEY* pair, const std::string& encoded) {
    const auto wrapped = unbase64(encoded);
    Owned<EVP_PKEY_CTX, EVP_PKEY_CTX_free> ctx(EVP_PKEY_CTX_new(pair, nullptr), EVP_PKEY_CTX_free);
    if (wrapped.empty() || !ctx ||
        EVP_PKEY_decrypt_init(ctx.get()) <= 0 ||
        EVP_PKEY_CTX_set_rsa_padding(ctx.get(), RSA_PKCS1_OAEP_PADDING) <= 0 ||
        EVP_PKEY_CTX_set_rsa_oaep_md(ctx.get(), EVP_sha256()) <= 0 ||
        EVP_PKEY_CTX_set_rsa_mgf1_md(ctx.get(), EVP_sha256()) <= 0) return {};
    std::string result(EVP_PKEY_size(pair), '\0');
    size_t length = result.size();
    if (EVP_PKEY_decrypt(ctx.get(), reinterpret_cast<unsigned char*>(result.data()), &length,
                         reinterpret_cast<const unsigned char*>(wrapped.data()), wrapped.size()) <= 0) return {};
    result.resize(length);
    return result;
}

bool decrypt(std::string& data, const std::string& key, const std::string& iv) {
    auto cipher = key.size() == 32 ? EVP_aes_256_cbc() :
                  key.size() == 24 ? EVP_aes_192_cbc() :
                  key.size() == 16 ? EVP_aes_128_cbc() : nullptr;
    const size_t prefix = iv.empty() ? 16 : 0;
    if (!cipher || (iv.empty() ? data.size() <= prefix : iv.size() != 16) ||
        (data.size() - prefix) % 16 != 0) return false;
    const char* ivBytes = iv.empty() ? data.data() : iv.data();
    Owned<EVP_CIPHER_CTX, EVP_CIPHER_CTX_free> ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    std::string clear(data.size() + 16, '\0');
    int size = 0, tail = 0;
    if (!ctx ||
        !EVP_DecryptInit_ex(ctx.get(), cipher, nullptr,
                            reinterpret_cast<const unsigned char*>(key.data()),
                            reinterpret_cast<const unsigned char*>(ivBytes)) ||
        !EVP_CIPHER_CTX_set_padding(ctx.get(), iv.empty() ? 1 : 0) ||
        !EVP_DecryptUpdate(ctx.get(), reinterpret_cast<unsigned char*>(clear.data()), &size,
                           reinterpret_cast<const unsigned char*>(data.data() + prefix), data.size() - prefix) ||
        !EVP_DecryptFinal_ex(ctx.get(), reinterpret_cast<unsigned char*>(clear.data() + size), &tail)) return false;
    clear.resize(size + tail);
    data.swap(clear);
    return true;
}

bool decompress(std::string& data, size_t size, bool raw) {
    if (size == 0 || size > maxResource) return false;
    std::string clear(size + 1, '\0');
    z_stream stream{};
    stream.next_in = reinterpret_cast<Bytef*>(data.data());
    stream.avail_in = data.size();
    stream.next_out = reinterpret_cast<Bytef*>(clear.data());
    stream.avail_out = clear.size();
    if (inflateInit2(&stream, raw ? -MAX_WBITS : MAX_WBITS) != Z_OK) return false;
    const int status = inflate(&stream, Z_FINISH);
    inflateEnd(&stream);
    if (status != Z_STREAM_END || stream.total_out != size) return false;
    clear.resize(size);
    OPENSSL_cleanse(data.data(), data.size());
    data.swap(clear);
    return true;
}

bool readEntry(zip_t* book, zip_uint64_t index, std::string& bytes, size_t limit) {
    zip_stat_t info;
    if (zip_stat_index(book, index, 0, &info) != 0 || !(info.valid & ZIP_STAT_SIZE) ||
        info.size > limit) return false;
    Owned<zip_file_t, zip_fclose> entry(zip_fopen_index(book, index, 0), zip_fclose);
    if (!entry) return false;
    bytes.resize(info.size);
    size_t offset = 0;
    while (offset < bytes.size()) {
        const auto count = zip_fread(entry.get(), bytes.data() + offset, bytes.size() - offset);
        if (count <= 0) return false;
        offset += count;
    }
    char extra;
    return zip_fread(entry.get(), &extra, 1) == 0;
}


bool named(xmlNode* node, const char* name, const char* ns = nullptr) {
    return node && node->type == XML_ELEMENT_NODE && xmlStrEqual(node->name, BAD_CAST name) &&
           (!ns || (node->ns && xmlStrEqual(node->ns->href, BAD_CAST ns)));
}

xmlNode* child(xmlNode* node, const char* name, const char* ns = nullptr) {
    if (node)
        for (auto* item = node->children; item; item = item->next)
            if (named(item, name, ns)) return item;
    return nullptr;
}

std::string attribute(xmlNode* node, const char* name) {
    xmlChar* value = node ? xmlGetNoNsProp(node, BAD_CAST name) : nullptr;
    std::string text = value ? reinterpret_cast<const char*>(value) : "";
    xmlFree(value);
    return text;
}


struct Protection {
    int method = 0;
    size_t size = 0;
};

Owned<xmlDoc, xmlFreeDoc> parseXml(const std::string& bytes) {
    Owned<xmlDoc, xmlFreeDoc> doc(xmlReadMemory(bytes.data(), bytes.size(), nullptr, nullptr,
        XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING), xmlFreeDoc);
    if (doc && (doc->extSubset || (doc->intSubset &&
        (doc->intSubset->ExternalID || doc->intSubset->SystemID || doc->intSubset->children)))) doc.reset();
    return doc;
}

// Older MuPDF has no fixed-layout viewport. Make the spine readable in
// document order by dropping positioning styles and page-number overlays.
bool dumpXml(xmlDoc* doc, std::string& data) {
    xmlChar* xml = nullptr;
    int size = 0;
    xmlDocDumpMemory(doc, &xml, &size);
    const bool valid = xml && size > 0;
    if (valid) data.assign(reinterpret_cast<const char*>(xml), size);
    xmlFree(xml);
    return valid;
}

void removeNode(xmlNode* node) {
    xmlUnlinkNode(node);
    xmlFreeNode(node);
}

bool hasWord(const xmlChar* value, const char* word) {
    if (!value) return false;
    const std::string text(reinterpret_cast<const char*>(value));
    const auto size = std::strlen(word);
    const char* whitespace = " \t\r\n";
    for (auto start = text.find_first_not_of(whitespace); start != std::string::npos;) {
        const auto end = text.find_first_of(whitespace, start);
        if (std::min(end, text.size()) - start == size && text.compare(start, size, word) == 0)
            return true;
        start = end == std::string::npos ? end : text.find_first_not_of(whitespace, end);
    }
    return false;
}

bool stripFixedLayoutMetadata(xmlDoc* doc) {
    const auto root = xmlDocGetRootElement(doc);
    auto* metadata = child(root, "metadata");
    bool fixed = false;
    for (auto* node = metadata ? metadata->children : nullptr; node;) {
        auto* next = node->next;
        if (named(node, "meta")) {
            const bool isLegacy = attribute(node, "name") == "fixed-layout" && attribute(node, "content") == "true";
            xmlChar* value = attribute(node, "property") == "rendition:layout" ? xmlNodeGetContent(node) : nullptr;
            const bool isFixed = isLegacy || hasWord(value, "pre-paginated");
            xmlFree(value);
            if (isFixed) {
                fixed = true;
                removeNode(node);
            }
        }
        node = next;
    }
    return fixed;
}

void removePositioning(xmlNode* root) {
    for (auto* node = root->children; node;) {
        auto* next = node->next;
        if (node->type == XML_ELEMENT_NODE && !named(node, "svg")) {
            auto* type = xmlGetNsProp(node, BAD_CAST "type", BAD_CAST "http://www.idpf.org/2007/ops");
            const bool pagebreak = hasWord(type, "pagebreak");
            xmlFree(type);
            if (pagebreak || named(node, "style") ||
                (named(node, "link") && attribute(node, "rel") == "stylesheet")) {
                removeNode(node);
            } else {
                xmlUnsetProp(node, BAD_CAST "style");
                removePositioning(node);
            }
        }
        node = next;
    }
}

void flowPage(std::string& bytes) {
    auto xml = parseXml(bytes);
    auto* root = xml ? xmlDocGetRootElement(xml.get()) : nullptr;
    auto* body = child(root, "body");
    if (!body) return;
    auto* head = child(root, "head");
    if (!head) {
        head = xmlNewNode(root->ns, BAD_CAST "head");
        if (!head) return;
        xmlAddPrevSibling(body, head);
    }
    removePositioning(root);
    // Reset the wrappers as well as the image. A full-page image in a
    // default figure margin otherwise leaves extra blank pages in MuPDF.
    constexpr char pageStyle[] =
        "html, body, div, figure { margin: 0; padding: 0; border: 0; } "
        "img { display: block; max-width: 100%; max-height: 100%; }";
    if (xmlNewChild(head, head->ns, BAD_CAST "style", BAD_CAST pageStyle))
        dumpXml(xml.get(), bytes);
}

std::string archivePath(const std::string& base, const std::string& href) {
    auto raw = href.substr(0, href.find('#'));
    if (raw.empty() || raw.find("%00") != std::string::npos) return {};
    char* decoded = xmlURIUnescapeString(raw.c_str(), 0, nullptr);
    if (!decoded) return {};
    std::string name(decoded);
    xmlFree(decoded);
    if (name.empty() || name.front() == '/' || name.find_first_of("\\:?") != std::string::npos) return {};
    const auto slash = base.find_last_of('/');
    const auto path = (slash == std::string::npos ? std::string{} : base.substr(0, slash + 1)) + name;
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= path.size()) {
        const auto end = path.find('/', start);
        const auto part = path.substr(start, end == std::string::npos ? end : end - start);
        if (part == "..") {
            if (parts.empty()) return {};
            parts.pop_back();
        } else if (!part.empty() && part != ".") parts.push_back(part);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    std::string result;
    for (const auto& part : parts) {
        if (!result.empty()) result += '/';
        result += part;
    }
    return result;
}

bool loadProtection(zip_t* book, std::map<zip_int64_t, Protection>& entries) {
    const auto index = zip_name_locate(book, encryptionPath, 0);
    std::string manifest;
    if (index < 0 || !readEntry(book, index, manifest, 1024 * 1024)) return false;
    const auto xml = parseXml(manifest);
    auto* root = xml ? xmlDocGetRootElement(xml.get()) : nullptr;
    if (!named(root, "encryption", "urn:oasis:names:tc:opendocument:xmlns:container")) return false;
    for (auto* node = root->children; node; node = node->next) {
        if (node->type != XML_ELEMENT_NODE) continue;
        if (!named(node, "EncryptedData", xmlenc)) return false;
        const auto algo = attribute(child(node, "EncryptionMethod", xmlenc), "Algorithm");
        if (algo == "http://www.idpf.org/2008/embedding" || algo == "http://ns.adobe.com/pdf/enc#RC") continue;
        if (algo != std::string(xmlenc) + "aes256-cbc") return false;
        const auto uri = attribute(child(child(node, "CipherData", xmlenc), "CipherReference", xmlenc), "URI");
        const auto name = archivePath({}, uri);
        const auto item = name.empty() ? -1 : zip_name_locate(book, name.c_str(), 0);
        if (item < 0 || item == index) return false;
        Protection protection;
        auto* properties = child(node, "EncryptionProperties", xmlenc);
        auto* compression = child(child(properties, "EncryptionProperty", xmlenc), "Compression");
        if (compression) {
            const auto method = attribute(compression, "Method");
            const auto length = attribute(compression, "OriginalLength");
            if ((method != "0" && method != "8") || length.empty() || length.size() > 8 ||
                length.find_first_not_of("0123456789") != std::string::npos) return false;
            protection.method = method == "8" ? 8 : 0;
            protection.size = std::stoul(length);
            if (protection.size > maxResource || (protection.method == 8 && !protection.size)) return false;
        }
        if (!entries.emplace(item, protection).second) return false;
    }
    return !entries.empty();
}

void collectText(xmlNode* root, std::string& text) {
    for (auto* node = root; node; node = node->next) {
        if (node->type == XML_TEXT_NODE || node->type == XML_CDATA_SECTION_NODE) {
            if (!node->content) continue;
            for (auto* chr = node->content; *chr; ++chr) {
                if (*chr == '\n' || *chr == '\r' || *chr == '\t' || *chr == ' ') {
                    if (!text.empty() && text.back() != ' ' && text.back() != '\n') text += ' ';
                } else text += static_cast<char>(*chr);
            }
        } else if (node->type == XML_ELEMENT_NODE &&
                   !named(node, "script") && !named(node, "style") && !named(node, "iframe") &&
                   !named(node, "object") && !named(node, "svg")) {
            const bool block = named(node, "p") || named(node, "div") || named(node, "li") ||
                named(node, "br") || named(node, "blockquote") || named(node, "section") ||
                named(node, "h1") || named(node, "h2") || named(node, "h3") || named(node, "h4");
            if (block && !text.empty() && text.back() != '\n') text += '\n';
            collectText(node->children, text);
            if (block && !text.empty() && text.back() != '\n') text += '\n';
        }
    }
}

struct Wipe {
    std::string& bytes;
    ~Wipe() { if (!bytes.empty()) OPENSSL_cleanse(bytes.data(), bytes.size()); }
};

HttpResponse request(const HttpOptions& http, const std::string& origin, const std::string& path,
                     const json& body, const std::string& bearer = {}, const std::string& key = {}) {
    HttpOptions options = http;
    options.baseUrl = origin;
    HttpRequest req;
    req.path = path;
    req.followRedirects = false;
    if (!body.is_null()) {
        req.method = "POST";
        req.contentType = "application/json";
        req.body = body.dump();
    }
    if (!bearer.empty()) req.headers["Authorization"] = "Bearer " + bearer;
    if (!key.empty()) req.query.emplace_back("key", key);
    return send(options, req);
}

json response(const HttpResponse& reply) {
    if (reply.status != 200 || reply.body.size() > 1024 * 1024) return nullptr;
    auto parsed = json::parse(reply.body, nullptr, false);
    if (parsed.is_discarded()) return nullptr;
    return parsed;
}

std::string checkoutFor(const json& rows, const std::string& uid, const std::string& isbn, int64_t& expires) {
    if (!rows.is_array()) return {};
    std::string id;
    for (const auto& row : rows) {
        if (!row.is_object()) continue;
        const json doc = row.value("document", json::object());
        const json values = doc.value("fields", json::object());
        if (str(values.value("uid", json::object()), "stringValue") != uid ||
            str(values.value("material_id", json::object()), "stringValue") != isbn) continue;
        auto path = str(doc, "name");
        auto slash = path.find_last_of('/');
        if (slash == std::string::npos || slash + 1 == path.size() || !id.empty()) return {};
        id = path.substr(slash + 1);
        expires = parseTime(str(values.value("end", json::object()), "timestampValue"));
    }
    return id;
}

json where(const char* name, const char* operation, const char* type, const json& value) {
    return {{"fieldFilter", {{"field", {{"fieldPath", name}}}, {"op", operation},
                             {"value", {{type, value}}}}}};
}

}  // namespace


struct LoanReader::Impl {
    std::string archive;
    std::string key, iv, binding, package;
    std::map<std::string, std::string> mediaTypes;
    Owned<zip_t, zip_discard> book{nullptr, zip_discard};
    std::map<zip_int64_t, Protection> entries;
    std::vector<zip_int64_t> spine;

    bool read(zip_uint64_t index, std::string& bytes, size_t limit) {
        if (!readEntry(book.get(), index, bytes, limit)) return false;
        const auto protection = entries.find(index);
        if (protection == entries.end()) return true;
        if (!decrypt(bytes, key, iv)) return false;
        const auto [method, size] = protection->second;
        if (size > limit) return false;
        if (method == 8) return decompress(bytes, size, iv.empty());
        if (size) {
            if (bytes.size() < size || bytes.size() - size > 16) return false;
            bytes.resize(size);
        }
        return true;
    }

    ~Impl() { Wipe wipeKey{key}, wipeIv{iv}; }
};

LoanReader::LoanReader() : impl_(std::make_unique<Impl>()) {}
LoanReader::~LoanReader() = default;

OfflineLoan::~OfflineLoan() {
    Wipe wipeKey{key}, wipeIv{iv}, wipeArchive{archive};
}

std::unique_ptr<OfflineLoan> loadOfflineLoan(const std::string& dir, const std::string& accountKey) {
    auto payload = readOfflineCache(dir, accountKey);
    Wipe wipePayload{payload};
    const auto separator = payload.find('\n');
    if (separator == std::string::npos || separator > 8191 || payload.size() - separator - 1 > maxLoanArchiveBytes)
        return {};
    auto header = json::parse(payload.begin(), payload.begin() + separator, nullptr, false);
    if (!header.is_object() || !header.contains("loan") || !header["loan"].is_object()) return {};
    auto stored = std::make_unique<OfflineLoan>();
    auto encodedKey = str(header, "key");
    Wipe wipeEncoded{encodedKey};
    if (auto it = header.find("key"); it != header.end() && it->is_string()) {
        auto& encoded = it->get_ref<std::string&>();
        OPENSSL_cleanse(encoded.data(), encoded.size());
    }
    stored->key = unbase64(encodedKey);
    stored->iv = unbase64(str(header, "iv"));
    if ((stored->key.size() != 16 && stored->key.size() != 24 && stored->key.size() != 32) ||
        (!stored->iv.empty() && stored->iv.size() != 16)) return {};
    stored->binding = str(header, "binding");
    stored->metadata = std::move(header["loan"]);
    stored->archive.assign(payload.data() + separator + 1, payload.size() - separator - 1);
    return stored;
}

bool offlineLoanUsable(const json& metadata, int64_t now) {
    const auto checked = metadata.value("checkedAt", int64_t{0});
    const auto floor = std::max(checked, metadata.value("lastOpenedAt", int64_t{0}));
    const auto end = metadata.value("until", int64_t{0});
    return checked > 0 && now >= floor && now < end;
}

std::unique_ptr<LoanReader> LoanReader::resumeOffline(OfflineLoan& loan) {
    auto reader = open(std::move(loan.archive), loan.key, loan.iv);
    if (reader) reader->impl_->binding = loan.binding;
    return reader;
}

bool LoanReader::saveOffline(const std::string& dir, const std::string& accountKey, const json& metadata) const {
    json header{{"loan", metadata}, {"key", base64(impl_->key)}, {"iv", base64(impl_->iv)}, {"binding", impl_->binding}};
    auto headerText = header.dump();
    Wipe wipeHeader{headerText};
    auto& encoded = header["key"].get_ref<std::string&>();
    OPENSSL_cleanse(encoded.data(), encoded.size());
    if (headerText.size() >= 8191) return false;
    std::string payload;
    payload.reserve(headerText.size() + 1 + impl_->archive.size());
    Wipe wipePayload{payload};
    payload += headerText;
    payload += '\n';
    payload += impl_->archive;
    return saveOfflineCache(dir, accountKey, payload);
}

std::unique_ptr<LoanReader> LoanReader::open(std::string archive, std::string key, std::string iv) {
    std::unique_ptr<LoanReader> reader(new LoanReader);
    auto& state = *reader->impl_;
    state.archive = std::move(archive);
    state.key = std::move(key);
    state.iv = std::move(iv);
    auto* source = zip_source_buffer_create(state.archive.data(), state.archive.size(), 0, nullptr);
    if (!source) return {};
    state.book.reset(zip_open_from_source(source, ZIP_RDONLY | ZIP_CHECKCONS, nullptr));
    if (!state.book) {
        zip_source_free(source);
        return {};
    }
    auto* book = state.book.get();
    std::string mime, metadata;
    const auto containerIndex = zip_name_locate(book, "META-INF/container.xml", 0);
    const auto mimeIndex = zip_name_locate(book, "mimetype", 0);
    if (zip_get_num_entries(book, 0) > 10000 || mimeIndex < 0 ||
        !readEntry(book, mimeIndex, mime, 128) || mime != "application/epub+zip" ||
        containerIndex < 0 || !readEntry(book, containerIndex, metadata, 1024 * 1024) ||
        !loadProtection(book, state.entries)) return {};

    auto container = parseXml(metadata);
    auto* root = container ? xmlDocGetRootElement(container.get()) : nullptr;
    const auto opf = archivePath({}, attribute(child(child(root, "rootfiles"), "rootfile"), "full-path"));
    const auto packageIndex = opf.empty() ? -1 : zip_name_locate(book, opf.c_str(), 0);
    if (packageIndex < 0 || !readEntry(book, packageIndex, metadata, 1024 * 1024)) return {};
    auto package = parseXml(metadata);
    root = package ? xmlDocGetRootElement(package.get()) : nullptr;
    auto* manifest = child(root, "manifest");
    auto* spine = child(root, "spine");
    if (!manifest || !spine) return {};
    state.package = opf;
    std::map<std::string, zip_int64_t> docs;
    for (auto* item = manifest->children; item; item = item->next) {
        if (!named(item, "item")) continue;
        const auto type = attribute(item, "media-type");
        const auto path = archivePath(opf, attribute(item, "href"));
        if (!path.empty()) state.mediaTypes.emplace(path, type);
        if (type != "application/xhtml+xml") continue;
        const auto id = attribute(item, "id");
        if (id.empty() || path.empty()) return {};
        const auto index = zip_name_locate(book, path.c_str(), 0);
        if (index < 0 || !docs.emplace(id, index).second) return {};
    }
    bool hasProtectedChapter = false;
    for (auto* item = spine->children; item; item = item->next) {
        if (!named(item, "itemref") || attribute(item, "linear") == "no") continue;
        const auto found = docs.find(attribute(item, "idref"));
        if (found == docs.end()) return {};
        state.spine.push_back(found->second);
        hasProtectedChapter = hasProtectedChapter || state.entries.count(found->second);
    }
    if (!hasProtectedChapter) return {};
    return reader;
}

size_t LoanReader::sections() const { return impl_->spine.size(); }

const std::string& LoanReader::packagePath() const { return impl_->package; }

bool LoanReader::resource(const std::string& path, std::string& bytes, std::string& mediaType) {
    const auto name = archivePath({}, path);
    if (name.empty() || name == encryptionPath) return false;
    static const std::vector<std::string> supported{
        "application/xhtml+xml", "text/html", "text/css", "application/x-dtbncx+xml",
        "image/png", "image/jpeg", "image/gif", "image/svg+xml", "image/webp",
        "font/otf", "font/ttf", "font/woff", "font/woff2", "application/vnd.ms-opentype",
        "application/font-woff", "application/x-font-ttf", "application/x-font-opentype"
    };
    if (name == impl_->package) {
        mediaType = "application/oebps-package+xml";
    } else {
        const auto media = impl_->mediaTypes.find(name);
        if (media == impl_->mediaTypes.end() ||
            std::find(supported.begin(), supported.end(), media->second) == supported.end()) return false;
        mediaType = media->second;
    }

    const auto index = zip_name_locate(impl_->book.get(), name.c_str(), 0);
    return index >= 0 && impl_->read(index, bytes, maxResource);
}

bool LoanReader::renderEpub(std::string& bytes, bool flowFixedLayout) {
    constexpr size_t maxClearBytes = 64u * 1024 * 1024;
    struct Entry {
        std::string bytes;
        ~Entry() { Wipe wipe{bytes}; }
    };
    // zip_close reads the replacement buffers. Keep them alive until the
    // ZIP has been finalized, then clear the decrypted resource bytes.
    std::list<Entry> content;
    Owned<zip_source_t, zip_source_free> source(
        zip_source_buffer_create(impl_->archive.data(), impl_->archive.size(), 0, nullptr),
        zip_source_free);
    if (!source) return false;
    Owned<zip_t, zip_discard> copy(zip_open_from_source(source.get(), 0, nullptr), zip_discard);
    if (!copy) return false;
    zip_source_keep(source.get());

    const auto replace = [&](zip_uint64_t index, const std::string& data) {
        auto* item = zip_source_buffer(copy.get(), data.data(), data.size(), 0);
        if (!item) return false;
        if (zip_file_replace(copy.get(), index, item, 0) == 0) return true;
        zip_source_free(item);
        return false;
    };

    std::set<zip_int64_t> flowSpine;
    if (flowFixedLayout) {
        auto& package = content.emplace_back().bytes;
        const auto index = zip_name_locate(copy.get(), impl_->package.c_str(), 0);
        if (index < 0 || !readEntry(impl_->book.get(), index, package, 1024 * 1024)) return false;
        auto xml = parseXml(package);
        if (xml && stripFixedLayoutMetadata(xml.get())) {
            if (!dumpXml(xml.get(), package) || !replace(index, package)) return false;
            flowSpine.insert(impl_->spine.begin(), impl_->spine.end());
        }
    }

    size_t clearSize = 0;
    const auto renderEntry = [&](zip_int64_t index, bool flow) {
        auto& data = content.emplace_back().bytes;
        if (!impl_->read(index, data, maxResource)) return false;
        if (flow) flowPage(data);
        if (data.size() > maxClearBytes - clearSize || !replace(index, data)) return false;
        clearSize += data.size();
        return true;
    };
    for (const auto& entry : impl_->entries)
        if (!renderEntry(entry.first, flowSpine.erase(entry.first) != 0)) return false;
    for (const auto index : flowSpine)
        if (!renderEntry(index, true)) return false;

    // Preserve standard font obfuscation entries, which the EPUB renderer
    // handles using the package metadata.
    const auto manifestIndex = zip_name_locate(copy.get(), encryptionPath, 0);
    auto& manifest = content.emplace_back().bytes;
    if (manifestIndex < 0 || !readEntry(impl_->book.get(), manifestIndex, manifest, 1024 * 1024)) return false;
    const auto encryption = parseXml(manifest);
    auto* root = encryption ? xmlDocGetRootElement(encryption.get()) : nullptr;
    if (!root) return false;
    bool fontEntries = false;
    for (auto* node = root->children; node;) {
        auto* next = node->next;
        if (named(node, "EncryptedData", xmlenc)) {
            const auto algo = attribute(child(node, "EncryptionMethod", xmlenc), "Algorithm");
            if (algo == std::string(xmlenc) + "aes256-cbc") {
                xmlUnlinkNode(node);
                xmlFreeNode(node);
            } else {
                fontEntries = true;
            }
        }
        node = next;
    }
    if (fontEntries) {
        xmlChar* xml = nullptr;
        int size = 0;
        xmlDocDumpMemory(encryption.get(), &xml, &size);
        if (!xml || size <= 0) {
            xmlFree(xml);
            return false;
        }
        auto& fonts = content.emplace_back().bytes;
        fonts.assign(reinterpret_cast<const char*>(xml), size);
        xmlFree(xml);
        if (!replace(manifestIndex, fonts)) return false;
    } else if (zip_delete(copy.get(), manifestIndex) != 0) {
        return false;
    }

    if (zip_close(copy.get()) != 0) return false;
    copy.release();
    zip_stat_t info;
    zip_stat_init(&info);
    if (zip_source_stat(source.get(), &info) != 0 || !(info.valid & ZIP_STAT_SIZE) ||
        info.size == 0 || info.size > maxClearBytes || zip_source_open(source.get()) != 0) return false;
    bytes.resize(info.size);
    size_t offset = 0;
    while (offset < bytes.size()) {
        const auto size = zip_source_read(source.get(), bytes.data() + offset, bytes.size() - offset);
        if (size <= 0) break;
        offset += size;
    }
    return zip_source_close(source.get()) == 0 && offset == bytes.size();
}

Result LoanReader::section(size_t index) {
    const auto failure = Result::fail("reader_format", "Couldn't display this section of the e-book");
    if (index >= sections()) return failure;
    const auto entry = impl_->spine[index];
    std::string bytes;
    Wipe wipe{bytes};
    if (!impl_->read(entry, bytes, maxChapter)) return failure;
    const auto xhtml = parseXml(bytes);
    auto* root = xhtml ? xmlDocGetRootElement(xhtml.get()) : nullptr;
    auto* body = child(root, "body");
    if (!body) return failure;
    std::string text;
    collectText(body->children, text);
    return Result::success({{"text", std::move(text)}});
}

std::string refusalReason(const HttpResponse& reply) {
    if (reply.status == 0) return reply.error.empty() ? "no answer" : reply.error;
    std::string reason = "HTTP " + std::to_string(reply.status);
    const auto body = json::parse(reply.body, nullptr, false);
    const auto error = body.is_object() ? body.value("error", json()) : json();
    if (!error.is_object()) return reason;
    // Only the two fields meant for people, on one line and cut to fit a dialog.
    for (const char* field : {"status", "message"}) {
        auto text = str(error, field);
        for (auto& ch : text)
            if (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7f) ch = ' ';
        constexpr size_t limit = 200;
        if (text.size() > limit) {
            size_t end = limit;
            while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
            text.resize(end);
            text += "...";
        }
        if (!text.empty()) reason += ", " + text;
    }
    return reason;
}

Result downloadLoanEpub(const HttpOptions& http, const std::string& wdbToken,
                        const std::string& firebaseKey, const json& loan, const std::string& stateDir,
                        std::unique_ptr<LoanReader>& reader, OfflineLoan* retained, const Progress& progress) {
    auto isbn = str(loan, "isbn");
    isbn.erase(std::remove(isbn.begin(), isbn.end(), '-'), isbn.end());
    if (isbn.empty() || isbn.find_first_not_of("0123456789X") != std::string::npos)
        return Result::fail("unsupported", "This loan has no ISBN for the Biblo reader");

    const auto authReply = request(http, "https://identitytoolkit.googleapis.com",
        "v1/accounts:signInWithCustomToken", {{"token", wdbToken}, {"returnSecureToken", true}}, {}, firebaseKey);
    const auto auth = response(authReply);
    const auto idToken = str(auth, "idToken");
    const auto uid = firebaseUserId(idToken);
    if (uid.empty())
        return Result::fail("reader_auth", "Couldn't sign in to the Biblo reader", authReply.status);

    char date[32]{};
    const auto now = std::time(nullptr);
    std::tm utc{};
    if (!gmtime_r(&now, &utc) || !std::strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%SZ", &utc))
        return Result::fail("reader_auth", "Couldn't get the time for the Biblo reader");
    const json filters = json::array({where("uid", "EQUAL", "stringValue", uid),
        where("active", "EQUAL", "booleanValue", true),
        where("end", "GREATER_THAN", "timestampValue", date)});
    const json query = {{"structuredQuery", {
        {"from", json::array({{{"collectionId", "loans"}}})},
        {"where", {{"compositeFilter", {{"op", "AND"}, {"filters", filters}}}}}
    }}};
    const auto checkoutReply = request(http, "https://firestore.googleapis.com",
        std::string("v1/projects/") + firebaseProject + "/databases/(default)/documents/shared/application_data:runQuery", query, idToken);
    if (checkoutReply.status == 403)
        return Result::fail("reader_permission", "The Biblo reader denied access to its checkout service", checkoutReply.status);
    if (checkoutReply.status != 200)
        return Result::fail("reader_auth", "Couldn't check your loans in the Biblo reader", checkoutReply.status);
    int64_t checkoutEnd = 0;
    const auto checkout = checkoutFor(response(checkoutReply), uid, isbn, checkoutEnd);
    if (checkout.empty())
        return Result::fail("reader_checkout", "Open this loan once in the Biblo app, then try again");
    if (checkoutEnd <= now) return Result::fail("reader_expired", "This reading session has ended");

    Owned<EVP_PKEY_CTX, EVP_PKEY_CTX_free> generator(EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr), EVP_PKEY_CTX_free);
    EVP_PKEY* generated = nullptr;
    if (!generator || EVP_PKEY_keygen_init(generator.get()) <= 0 ||
        EVP_PKEY_CTX_set_rsa_keygen_bits(generator.get(), 2048) <= 0 ||
        EVP_PKEY_keygen(generator.get(), &generated) <= 0)
        return Result::fail("reader_key", "Couldn't set up the e-book download");
    Owned<EVP_PKEY, EVP_PKEY_free> pair(generated, EVP_PKEY_free);
    const auto publicKey = wrapPublicKey(pair.get());
    if (publicKey.empty()) return Result::fail("reader_key", "Couldn't set up the e-book download");
    const auto linkReply = request(http, std::string("https://europe-west1-") + firebaseProject + ".cloudfunctions.net",
        "Streaming-ebook_file_link_v2", {{"data", {{"checkoutId", checkout}, {"clientPublicKey", publicKey}}}}, idToken);
    const auto envelope = response(linkReply);
    const auto link = envelope.is_object() ? envelope.value("result", json::object()) : json::object();
    const auto url = str(link, "signedLink");
    if (url.compare(0, 8, "https://") != 0)
        return Result::fail("reader_download", "The Biblo reader didn't provide an e-book download (" +
                            refusalReason(linkReply) + ")", linkReply.status);
    const auto encodedIv = str(link, "iv");
    const auto iv = unbase64(encodedIv);
    auto unwrapped = unwrapKey(pair.get(), str(link, "wrappedKey"));
    Wipe wipeUnwrapped{unwrapped};
    auto key = encodedIv.empty() ? unhex(unwrapped) : unbase64(unwrapped);
    Wipe wipeKey{key};
    if ((!encodedIv.empty() && iv.size() != 16) || (key.size() != 32 && key.size() != 24 && key.size() != 16))
        return Result::fail("reader_key", "Couldn't unlock this e-book");

    const auto binding = json::array({uid, checkout, str(loan, "loanId"),
        url.substr(0, url.find_first_of("?#")), encodedIv}).dump();
    if (retained && retained->binding == binding && retained->key == key && retained->iv == iv)
        reader = LoanReader::open(std::move(retained->archive), key, iv);
    auto archive = reader ? std::string{} : readLoanCache(stateDir, binding, key, std::time(nullptr));
    if (!reader && !archive.empty()) reader = LoanReader::open(std::move(archive), key, iv);
    if (!reader) {
        const auto error = downloadInMemory(http, url, maxLoanArchiveBytes, archive, progress);
        if (error == kCancelled) return Result::fail(kCancelled, "Download cancelled");
        if (!error.empty()) return Result::fail("reader_download", error);
        reader = LoanReader::open(std::move(archive), key, iv);
        if (!reader) return Result::fail("reader_format", "Couldn't open the downloaded e-book");
        const int64_t fetchedAt = std::time(nullptr);
        const auto expires = std::min({checkoutEnd, loan.value("dueDate", int64_t{0}), fetchedAt + 24 * 60 * 60});
        if (expires > fetchedAt) saveLoanCache(stateDir, binding, key, reader->impl_->archive, expires);
    }
    reader->impl_->binding = binding;
    return Result::success({{"checkoutEnd", checkoutEnd}});
}

}  // namespace biblo::detail
