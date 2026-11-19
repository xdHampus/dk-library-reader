{ stdenvNoCC, cmake, symlinkJoin, zlib, libzip, libxml2, koboToolchain, toolchainFile }:

let
  build = pname: src: prefix: flags:
    stdenvNoCC.mkDerivation {
      inherit pname src;
      version = "kobo";
      nativeBuildInputs = [ cmake koboToolchain ];
      KOBO_TC = koboToolchain;
      KOBO_PREFIX = prefix;
      dontStrip = true;
      dontPatchELF = true;
      cmakeFlags = [
        "-DCMAKE_TOOLCHAIN_FILE=${toolchainFile}"
        "-DCMAKE_POSITION_INDEPENDENT_CODE=ON"
        "-DBUILD_SHARED_LIBS=OFF"
        "-DCMAKE_INSTALL_LIBDIR=lib"
        "-DCMAKE_INSTALL_INCLUDEDIR=include"
      ] ++ flags;
    };
  zlibKobo = build "zlib-kobo" zlib.src "" [
    "-DZLIB_BUILD_SHARED=OFF"
    "-DZLIB_BUILD_TESTING=OFF"
  ];
  zipKobo = build "libzip-kobo" libzip.src zlibKobo [
    "-DCMAKE_PREFIX_PATH=${zlibKobo}"
    "-DBUILD_TOOLS=OFF"
    "-DBUILD_REGRESS=OFF"
    "-DBUILD_EXAMPLES=OFF"
    "-DBUILD_DOC=OFF"
    "-DENABLE_BZIP2=OFF"
    "-DENABLE_LZMA=OFF"
    "-DENABLE_ZSTD=OFF"
    "-DENABLE_OPENSSL=OFF"
    "-DENABLE_GNUTLS=OFF"
    "-DENABLE_MBEDTLS=OFF"
  ];
  xmlKobo = build "libxml2-kobo" libxml2.src "" [
    "-DLIBXML2_WITH_ICONV=OFF"
    "-DLIBXML2_WITH_ICU=OFF"
    "-DLIBXML2_WITH_LZMA=OFF"
    "-DLIBXML2_WITH_ZLIB=OFF"
    "-DLIBXML2_WITH_PYTHON=OFF"
    "-DLIBXML2_WITH_PROGRAMS=OFF"
    "-DLIBXML2_WITH_TESTS=OFF"
    "-DLIBXML2_WITH_MODULES=OFF"
  ];
in symlinkJoin {
  name = "kobo-reader-deps";
  paths = [ zlibKobo zipKobo xmlKobo ];
}
