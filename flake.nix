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
      koboLib = pkgs.callPackage ./lib/cross/kobo/default.nix { };
      koboPlugin = pkgs.callPackage ./koreader/kobo.nix { libbibloKobo = koboLib; };
      mcp = pkgs.callPackage ./mcp/package.nix { };
    in {
      packages.${system} = {
        default = koplugin;
        inherit libbiblo koplugin mcp;
        kobo = koboPlugin;
        kobo-lib = koboLib;
      };

      apps.${system}.mcp = { type = "app"; program = "${mcp}/bin/biblo-mcp"; };

      devShells.${system}.default = pkgs.mkShell {
        packages = with pkgs; [
          cmake gnumake pkg-config gdb
          libcpr nlohmann_json curl luajit openssl zlib libzip libxml2
          gtk2 webkitgtk_4_1                     # Kindle catalogue and EPUB viewer
          xvfb-run xdotool imagemagick           # screenshots
        ];
        BIBLO_EPUBJS_TARBALL = pkgs.fetchurl {
          url = "https://registry.npmjs.org/epubjs/-/epubjs-0.3.93.tgz";
          hash = "sha256-GAszBZyhXitPEp63/vbK4L9gBcAq9RlNE+XLSDeNU48=";
        };
        LUA_INCLUDE_DIR = "${pkgs.luajit}/include/luajit-2.1";
      };
    };
}
