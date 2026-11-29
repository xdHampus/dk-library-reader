{
  description = "Biblo on e-readers: libbiblo, a KOReader plugin and a native Kindle app";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";

  outputs = { self, nixpkgs }:
    let
      system = "x86_64-linux";
      # GTK 2 is what the Kindle itself runs, so the desktop preview needs it
      # even though nixpkgs is phasing it out.
      pkgs = import nixpkgs {
        inherit system;
        config.problems.handlers."gtk+".broken = "ignore";
      };

      # The library for this machine, with the Lua entry point. KOReader's
      # LuaJIT supplies the lua_* symbols, so it only needs the headers.
      libbiblo = pkgs.callPackage ./lib/package.nix { lua = pkgs.luajit; };

      koplugin = pkgs.callPackage ./koreader/package.nix { inherit libbiblo; };
      # ARM builds of the Lua module, and the plugin with each one in lib/.
      koboLib = pkgs.callPackage ./lib/cross/ereader { };
      koboPlugin = pkgs.callPackage ./koreader/ereader.nix { libbibloArm = koboLib; };
      # KOReader's kindlepw2 family: jailbroken Kindles on firmware 5.16.2 and
      # below. Recipe by tblum (ereolenWrapper#28).
      kindlepw2Lib = pkgs.callPackage ./lib/cross/ereader { target = "kindlepw2"; };
      kindlepw2Plugin = pkgs.callPackage ./koreader/ereader.nix {
        libbibloArm = kindlepw2Lib;
        target = "kindlepw2";
      };
      # KOReader's kindlehf family: Kindles on firmware 5.16.3 and later.
      kindlehfLib = pkgs.callPackage ./lib/cross/ereader { target = "kindlehf"; };
      kindlehfPlugin = pkgs.callPackage ./koreader/ereader.nix {
        libbibloArm = kindlehfLib;
        target = "kindlehf";
      };
      mcp = pkgs.callPackage ./mcp/package.nix { };

      # ---- checks for lib/ and mcp/ (each package runs its ctest suite in
      # its check phase). Other parts add their own attrset and merge it
      # into checks below.
      libChecks = {
        # biblo-test (doctest), lua-binding (LuaJIT), operations-doc
        libbiblo = libbiblo;
        # mcp-golden
        mcp = mcp;
        # The plain C++ build without Lua, as the Kindle app links it.
        libbiblo-nolua = pkgs.callPackage ./lib/package.nix { lua = null; };
      };

      # The KOReader plugin's checks, under plain LuaJIT: unit tests, the draw
      # smoke test against the packaged plugin (real libbiblo, offline mock
      # data) and the Danish strings.
      koreaderChecks = {
        koreader-tests = pkgs.runCommand "biblo-koreader-tests" {
          nativeBuildInputs = [ pkgs.luajit ];
        } ''
          cp -r ${./koreader/test} test
          cp -r ${./koreader/tools} tools
          BIBLO_REQUIRE_LIB=1 luajit test/run.lua ${koplugin}/biblo.koplugin
          luajit tools/check-i18n.lua ${koplugin}/biblo.koplugin
          touch $out
        '';
        # The few places that can't read lib/VERSION must still match it.
        version-consistency = pkgs.runCommand "biblo-version-consistency" {
          nativeBuildInputs = [ pkgs.jq ];
        } ''
          want=$(cat ${./lib/VERSION})
          got=$(jq -r .version ${./mcp/mcpb/manifest.json})
          [ "$got" = "$want" ] || { echo "mcp/mcpb/manifest.json has $got, lib/VERSION $want"; exit 1; }
          grep -q "^## \[$want\]\|^## \[Unreleased\]" ${./CHANGELOG.md} || { echo "CHANGELOG.md has no section for $want"; exit 1; }
          touch $out
        '';
        # luacheck over the plugin and its tests (koreader/.luacheckrc).
        koreader-lint = pkgs.runCommand "biblo-koreader-lint" {
          nativeBuildInputs = [ pkgs.luaPackages.luacheck ];
        } ''
          cp -r ${./koreader/biblo.koplugin} biblo.koplugin
          cp -r ${./koreader/test} test
          cp ${./koreader/.luacheckrc} .luacheckrc
          luacheck biblo.koplugin test
          touch $out
        '';
      };

      # The Kindle app's checks: unit tests, the i18n key check and a smoke
      # run of every screen under Xvfb.
      epubjsTarball = pkgs.fetchurl {
        url = "https://registry.npmjs.org/epubjs/-/epubjs-0.3.93.tgz";
        hash = "sha256-GAszBZyhXitPEp63/vbK4L9gBcAq9RlNE+XLSDeNU48=";
      };
      kindleChecks = {
        kindle-tests = pkgs.callPackage ./kindle/check.nix { inherit epubjsTarball; };
      };
    in {
      checks.${system} = libChecks // koreaderChecks // kindleChecks;

      packages.${system} = {
        default = koplugin;
        inherit libbiblo koplugin mcp;
        kobo = koboPlugin;
        kobo-lib = koboLib;
        kindlepw2 = kindlepw2Plugin;
        kindlepw2-lib = kindlepw2Lib;
        kindlehf = kindlehfPlugin;
        kindlehf-lib = kindlehfLib;
      };

      apps.${system}.mcp = { type = "app"; program = "${mcp}/bin/biblo-mcp"; };


      devShells.${system}.default = pkgs.mkShell {
        packages = with pkgs; [
          cmake gnumake pkg-config gdb
          libcpr nlohmann_json curl luajit doctest openssl zlib libzip libxml2
          gtk2 webkitgtk_4_1                     # Kindle catalogue and EPUB viewer
          xvfb-run xdotool imagemagick           # screenshots
        ];
        BIBLO_EPUBJS_TARBALL = epubjsTarball;
        LUA_INCLUDE_DIR = "${pkgs.luajit}/include/luajit-2.1";
      };
    };
}
