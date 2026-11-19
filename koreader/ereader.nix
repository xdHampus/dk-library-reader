# The plugin as a directory you can drop straight onto an e-reader.
#
#   nix build .#kobo
#   scp -r result/biblo.koplugin kobo:/mnt/onboard/.adds/koreader/plugins/
#
#   nix build .#kindlepw2
#   cp -r result/biblo.koplugin /mnt/us/koreader/plugins/   (on the Kindle)
#
# Same Lua as the ordinary package, but with the ARM build of the library
# instead of the host one. The .so goes in lib/ because that is the only place
# KOReader looks: pluginloader.lua puts "<plugin_root>/lib/?.so" on
# package.cpath and nothing else.
{ lib, stdenvNoCC, libbibloArm, target ? "kobo" }:

stdenvNoCC.mkDerivation {
  pname = "biblo-koplugin-${target}";
  version = lib.fileContents ../lib/VERSION;

  src = lib.cleanSource ./biblo.koplugin;
  mock = lib.cleanSource ../lib/mock;

  dontConfigure = true;
  dontBuild = true;

  # The payload is an ARM shared object. The usual fixups are host tools and
  # would either fail on it or quietly rewrite something.
  dontStrip = true;
  dontPatchELF = true;

  installPhase = ''
    runHook preInstall
    dir="$out/biblo.koplugin"
    mkdir -p "$dir/lib"
    cp *.lua "$dir/"
    cp -r bibloviews icons "$dir/"
    cp ${libbibloArm}/lib/libbiblo_lua.so "$dir/lib/"
    cp -r "$mock" "$dir/mock"
    chmod -R u+w "$dir/mock"
    runHook postInstall
  '';

  meta = {
    description = "biblo.koplugin with the ${target} (ARM) build of libbiblo";
    license = lib.licenses.mit;
    platforms = [ "x86_64-linux" ];
  };
}
