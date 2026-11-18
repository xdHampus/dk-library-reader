{
  description = "eReolen for jailbroken Kindles: a native GTK2 app (desktop preview build)";

  inputs = {
    ereolenWrapper.url = "git+file:///home/dev/code/ereolenWrapper";
    nixpkgs.follows = "ereolenWrapper/nixpkgs";
  };

  outputs = { self, nixpkgs, ereolenWrapper, ... }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs { inherit system; };
      wrapper = ereolenWrapper.packages.${system}.ereolenWrapper;
    in {
      devShells.${system}.default = pkgs.mkShell {
        packages = with pkgs; [
          gnumake pkg-config gtk2 curl nlohmann_json
          libgourou            # acsmdownloader / adept_activate, desktop stand-in for ereolen-adept
          xvfb-run gdb xdotool imagemagick
        ];
        EREOLEN_WRAPPER = "${wrapper}";
      };
    };
}
