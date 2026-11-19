# biblo.koplugin for this machine: the Lua, the Lua C module and the mock data.
#
#   nix build .#koplugin
#   cp -rL result/biblo.koplugin ~/.config/koreader/plugins/
#
# The .so goes in lib/ because that is the only place KOReader looks:
# pluginloader.lua puts "<plugin_root>/lib/?.so" on package.cpath.
{ lib, stdenvNoCC, libbiblo }:

stdenvNoCC.mkDerivation {
  pname = "biblo-koplugin";
  version = lib.fileContents ../lib/VERSION;
  src = lib.cleanSource ./biblo.koplugin;

  dontConfigure = true;
  dontBuild = true;

  installPhase = ''
    runHook preInstall
    dir="$out/biblo.koplugin"
    mkdir -p "$dir/lib"
    cp *.lua "$dir/"
    cp -r bibloviews icons "$dir/"
    cp ${libbiblo}/lib/libbiblo_lua.so "$dir/lib/"
    cp -r ${libbiblo}/share/biblo/mock "$dir/mock"
    runHook postInstall
  '';

  meta = {
    description = "KOReader plugin for Biblo, the Danish public libraries' e-book service";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
  };
}
