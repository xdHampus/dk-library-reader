{ lib, stdenv, cmake, pkg-config, nlohmann_json, libcpr, curl }:

# biblo-mcp, with libbiblo compiled in and the demo data under share/biblo/mock.
stdenv.mkDerivation {
  pname = "biblo-mcp";
  version = lib.fileContents ../lib/VERSION;
  # The server's sources and the library's, nothing else.
  src = lib.fileset.toSource {
    root = ./..;
    fileset = lib.fileset.unions [ ./CMakeLists.txt ./src ./test ../lib/CMakeLists.txt ../lib/VERSION ../lib/WDB_API_KEY ../lib/src ../lib/include ../lib/mock ];
  };
  sourceRoot = "source/mcp";

  nativeBuildInputs = [ cmake pkg-config ];
  buildInputs = [ nlohmann_json libcpr curl ];

  # ctest mcp-golden: the server on the offline demo data.
  doCheck = true;

  meta = {
    description = "Biblo (Danish public libraries' e-books and audiobooks) as an MCP server";
    license = lib.licenses.mit;
    mainProgram = "biblo-mcp";
    platforms = lib.platforms.unix;
  };
}
