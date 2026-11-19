# E-reader cross-builds

Shared Nix recipes for Kobo and KOReader's two Kindle families, `kindlehf`
(firmware 5.16.3 and later) and `kindlepw2` (older firmware).
Contributed by tblum (ereolenWrapper#28) and carried over to libbiblo.
Both targets are available on `x86_64-linux` hosts:

```sh
nix build .#kobo-lib        # -> result/lib/libbiblo_lua.so
nix build .#kindlehf-lib
nix build .#kindlepw2-lib
nix build .#kobo            # -> result/biblo.koplugin, with the module in lib/
nix build .#kindlehf
nix build .#kindlepw2
```

The `-lib` outputs contain `lib/libbiblo_lua.so`, a Lua C module for KOReader.
Each derivation exposes its compiler as `passthru.toolchain`.

| Target | Compiler triple | Float ABI | Default KOReader baseline | LibreSSL headers |
|---|---|---|---|---|
| Kobo | `arm-kobo-linux-gnueabihf` | hard | `v2026.03` | `4.2.1` |
| Kindle (`kindlehf`) | `arm-kindlehf-linux-gnueabihf` | hard | `v2026.07.1` | `4.3.2` |
| Kindle (`kindlepw2`) | `arm-kindlepw2-linux-gnueabi` | softfp | `v2026.07.1` | `4.3.2` |

The `kindlehf` build is for Kindles on firmware **5.16.3 and later**, whose
userland is hard float; the `kindlepw2` build is for the PW2 family and later
on firmware **5.16.2 and below**. Use the one matching the KOReader installed.
See KOReader's
[installation guide](https://github.com/koreader/koreader/wiki/Installation-on-Kindle-devices).

[default.nix](default.nix) selects each platform's compiler flags, dependency
pins, fallback CA bundle path, and ABI ceilings. [toolchain.nix](toolchain.nix)
packages the prebuilt koxtoolchain compiler for Nix; [toolchain.cmake](toolchain.cmake)
configures CMake using `EREADER_TC`, `EREADER_PREFIX`, `EREADER_TRIPLE`, and
`EREADER_ARCH_FLAGS`.

curl and cpr are compiled statically with PIC. LibreSSL headers match the TLS
libraries extracted from the selected KOReader release. Lua headers are used
without linking a separate Lua runtime. The final module is checked for its ARM
float ABI, TLS dependencies, symbol-version ceilings, and Lua entry point.

## Runtime baseline overrides

The target fixes CPU flags, float ABI, and toolchain. The runtime baseline selects
the KOReader archive supplying the link-time TLS binaries and the matching
LibreSSL headers. The pinned default makes downloads reproducible, not an exact
installed KOReader version requirement. At runtime, the module uses KOReader's
installed libraries; no additional TLS libraries are deployed.

Use the package's `.override` API to select a baseline without changing recipes.
This runnable example explicitly selects the current Kindle default; replace
all four values together for another release:

```sh
nix build --impure --out-link result-kindlepw2 --expr '
	let flake = builtins.getFlake (toString ./.);
	in flake.packages.x86_64-linux.kindlepw2-lib.override {
		runtimeBaseline = {
			koreaderVersion = "v2026.07.1";
			koreaderHash = "sha256-6h9XXFRJKixnnRKLfzIQ/X1qh+X1of8fen/iCA/2j4Y=";
			libresslVersion = "4.3.2";
			libresslHash = "sha256-7fAa7iTGXWnmqe/LnUS82mgv+dTzu72V55Th36kIR7U=";
		};
	}'
```

The same API works on `.kobo`. `koreaderHash` hashes the upstream
`koreader-<target>-<version>.zip`; `libresslHash` hashes the matching upstream
LibreSSL tarball. Obtain each hash with `nix store prefetch-file --json <url>`.
Find the defaults in [default.nix](default.nix) and [libressl-sdk.nix](libressl-sdk.nix).
Partial baselines are rejected so versions and hashes must be supplied together.

Overrides do not change target ABI ceilings or expected TLS library names
(`libssl.so.60` and `libcrypto.so.57`). A release that changes those names needs
recipe changes. Identical names alone do not guarantee symbol compatibility;
check the installed TLS, C++ runtime, and Lua ABI before choosing a baseline.
The newest release may require symbols unavailable in an older installation.
Nix intentionally fetches fixed versions and hashes, not a moving "latest" URL.

The standalone build and QEMU smoke-test scripts remain Kobo-only under
[../kobo/](../kobo/README.md), including their ignored `work/` directory.
See [koreader/README.md](../../../koreader/README.md) for installing the plugin.

## Smoke test

```sh
lib/cross/ereader/qemu-smoke.sh kindlehf    # or kindlepw2, kobo
```

Runs `lib/cross/kobo/smoke.lua` under qemu-arm inside the LuaJIT of the
KOReader release the module was linked against: the module loads, reaches
Biblo over HTTPS (anonymously) and signs in the offline demo patron. It does
not test KOReader's UI or the device's own glibc; the build's symbol-version
check covers the latter.
