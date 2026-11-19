{ lib, stdenv, cmake, pkg-config, nlohmann_json, libcpr, curl, openssl, zlib, libzip, libxml2, doctest, lua ? null }:

stdenv.mkDerivation {
  pname = "libbiblo";
  version = lib.fileContents ./VERSION;
  src = lib.cleanSource ./.;

  nativeBuildInputs = [ cmake pkg-config ];
  buildInputs = [ nlohmann_json libcpr curl openssl zlib libzip libxml2 ] ++ lib.optional (lua != null) lua;
  # The unit tests (doctest) and, with a Lua, the binding test run under LuaJIT.
  checkInputs = [ doctest ];
  nativeCheckInputs = lib.optional (lua != null) lua;

  cmakeFlags = [ "-DBIBLO_TESTS=ON" ]
    ++ lib.optionals (lua != null) [
      "-DBIBLO_LUA=ON"
      "-DBIBLO_LUA_LINK=OFF"
      "-DLUA_INCLUDE_DIR=${lua}/include/luajit-2.1"
    ];

  doCheck = true;

  meta = {
    description = "Client library for the Biblo (Danish public libraries) e-book API";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
  };
}
