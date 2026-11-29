# `make -C kindle check` in the sandbox: unit tests, the i18n key check and
# the offline smoke run of every screen under Xvfb.
{ lib, stdenv, cmake, pkg-config, nlohmann_json, libcpr, curl, gtk2, glib, doctest,
  xvfb-run, makeFontsConf, dejavu_fonts, openssl, zlib, libzip, libxml2, webkitgtk_4_1, epubjsTarball }:

stdenv.mkDerivation {
  pname = "biblo-kindle-tests";
  version = lib.fileContents ../lib/VERSION;
  src = lib.fileset.toSource {
    root = ./..;
    fileset = lib.fileset.unions [ ../lib ../kindle ];
  };

  nativeBuildInputs = [ cmake pkg-config xvfb-run ];
  buildInputs = [ nlohmann_json libcpr curl gtk2 glib openssl zlib libzip libxml2 webkitgtk_4_1 ];
  BIBLO_EPUBJS_TARBALL = epubjsTarball;
  # The Makefile configures libbiblo itself.
  dontConfigure = true;
  FONTCONFIG_FILE = makeFontsConf { fontDirectories = [ dejavu_fonts ]; };

  buildPhase = ''
    runHook preBuild
    export HOME=$TMPDIR
    make -C kindle check DOCTEST_INCLUDE=${doctest}/include
    runHook postBuild
  '';
  installPhase = "touch $out";
}
