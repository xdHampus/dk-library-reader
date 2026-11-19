// File, URL and hashing helpers.
#include <sys/stat.h>

#include "../src/http.h"
#include "../src/mock.h"
#include "../src/sha256.h"
#include "support.h"

using namespace biblo::detail;

TEST_CASE("writeFileAtomic: private from creation, no temporary left") {
    fake::TempDir dir;
    std::string p = dir.path + "/sub/secret.json";
    REQUIRE(writeFileAtomic(p, "x", true));
    struct stat st{};
    REQUIRE(::stat(p.c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0600);
    CHECK(readFile(p) == "x");
    REQUIRE(writeFileAtomic(p, "yy", true));
    CHECK(readFile(p) == "yy");
    size_t entries = 0;
    for (auto& e : std::filesystem::directory_iterator(dir.path + "/sub")) { (void)e; ++entries; }
    CHECK(entries == 1);
    CHECK_FALSE(writeFileAtomic("/proc/definitely/not/writable", "x"));
}

TEST_CASE("fileExists and ensurePrivateDir") {
    fake::TempDir dir;
    CHECK_FALSE(fileExists(dir.path + "/none"));
    writeFileAtomic(dir.path + "/empty", "");
    CHECK_FALSE(fileExists(dir.path + "/empty"));
    writeFileAtomic(dir.path + "/full", "1");
    CHECK(fileExists(dir.path + "/full"));
    CHECK(ensurePrivateDir(dir.path + "/a/b"));
    std::filesystem::create_directory_symlink(dir.path + "/a", dir.path + "/link");
    CHECK_FALSE(ensurePrivateDir(dir.path + "/link"));  // a symlink is not trusted
}

TEST_CASE("safeFileName") {
    CHECK(safeFileName("9788702191271") == "9788702191271");
    CHECK(safeFileName("870970-basis:46633881") == "870970-basis_46633881");
    CHECK(safeFileName("../../etc/passwd") == "_.._etc_passwd");
    CHECK(safeFileName("..") == "");
    CHECK(safeFileName("///") == "");
    CHECK(safeFileName(std::string(500, 'a')).size() == 100);
}

TEST_CASE("percent-decoding and query strings") {
    CHECK(percentDecode("a%20b+c") == "a b c");
    CHECK(percentDecode("%zz%4%") == "%zz%4%");
    CHECK(percentDecode("%C3%A6") == "æ");
    CHECK(queryValue("x?q=%E2%82%AC&t=a#frag", "q") == "€");
    CHECK(queryValue("x?q=1&t=a#frag", "t") == "a");
    CHECK(queryValue("x", "q") == "");
    CHECK(queryValue("biblo://?code=abc", "code") == "abc");
    auto q = parseQuery("a=1&&b&c=x%3Dy");
    REQUIRE(q.size() == 3);
    CHECK(q[1] == std::make_pair(std::string("b"), std::string()));
    CHECK(q[2].second == "x=y");
    CHECK(urlEncode("a b/æ") == "a%20b%2F%C3%A6");
}

TEST_CASE("SHA-256 and HMAC test vectors") {
    CHECK(toHex(sha256("")) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(toHex(sha256("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(toHex(sha256(std::string(1000, 'a'))) ==
          "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3");
    // RFC 4231, test case 2.
    CHECK(toHex(hmacSha256("Jefe", "what do ya want for nothing?")) ==
          "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    // RFC 4231, test case 6: a key longer than the block.
    CHECK(toHex(hmacSha256(std::string(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First")) ==
          "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}
