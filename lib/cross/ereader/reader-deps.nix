{ stdenvNoCC, cmake, symlinkJoin, zlib, libzip, libxml2, target, triple, archFlags, toolchain, toolchainFile }:

let
  build = pname: src: prefix: flags:
    stdenvNoCC.mkDerivation {
      inherit pname src;
      version = target;
      nativeBuildInputs = [ cmake toolchain ];
      EREADER_TC = toolchain;
      EREADER_PREFIX = prefix;
      EREADER_TRIPLE = triple;
      EREADER_ARCH_FLAGS = archFlags;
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
  crossZlib = build "zlib-${target}" zlib.src "" [
    "-DZLIB_BUILD_SHARED=OFF"
    "-DZLIB_BUILD_TESTING=OFF"
  ];
  crossZip = build "libzip-${target}" libzip.src crossZlib [
    "-DCMAKE_PREFIX_PATH=${crossZlib}"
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
  crossXml = build "libxml2-${target}" libxml2.src "" [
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
  name = "${target}-reader-deps";
  paths = [ crossZlib crossZip crossXml ];
}
