{ lib, stdenv, cmake, pkg-config, nlohmann_json, libcpr, curl, openssl, zlib, libzip, libxml2, lua ? null }:

stdenv.mkDerivation {
  pname = "libbiblo";
  version = "0.2.0";
  src = lib.cleanSource ./.;

  nativeBuildInputs = [ cmake pkg-config ];
  buildInputs = [ nlohmann_json libcpr curl openssl zlib libzip libxml2 ] ++ lib.optional (lua != null) lua;

  cmakeFlags = [ "-DBIBLO_TESTS=ON" ]
    ++ lib.optionals (lua != null) [
      "-DBIBLO_LUA=ON"
      "-DBIBLO_LUA_LINK=OFF"
      "-DLUA_INCLUDE_DIR=${lua}/include/luajit-2.1"
    ];

  doCheck = true;

  meta = {
    description = "Client library for the Biblo (Danish public libraries) e-book API";
    license = lib.licenses.lgpl3Plus;
    platforms = lib.platforms.linux;
  };
}
