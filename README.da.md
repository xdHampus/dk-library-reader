<h1 align="center">dk-library-reader</h1>

<p align="center">
  <strong>Lån e-bøger fra de danske folkebiblioteker direkte på din e-bogslæser.</strong><br>
  Find, søg, lån og reservér fra <a href="https://biblo.dk">Biblo</a> på en Kobo eller en Kindle.
</p>

<p align="center">
  <a href="README.md">English</a> · Dansk
</p>

<table align="center">
  <tr>
    <td><img src="koreader/docs/screenshots/da/front-page.png" width="260" alt="Forsiden"></td>
    <td><img src="koreader/docs/screenshots/da/title.png" width="260" alt="En titel"></td>
    <td><img src="koreader/docs/screenshots/da/loans.png" width="260" alt="Lån"></td>
  </tr>
  <tr>
    <td align="center"><sub>Bibliotekets forside</sub></td>
    <td align="center"><sub>En titel, klar til lån</sub></td>
    <td align="center"><sub>Dine lån og din lånekvote</sub></td>
  </tr>
</table>

Biblo er folkebibliotekernes tjeneste for e-bøger og lydbøger, som afløste
eReolen i november 2026. Dette projekt bringer Biblo til e-bogslæsere: et
KOReader-plugin til Kobo og Kindle, en selvstændig Kindle-app og det
C++-bibliotek, de begge bygger på.

## Funktioner

- **Opdag** bibliotekets forside, titler der altid kan lånes, og de
  udvalgte kategorier.
- **Søg** med forslag mens du skriver, en knap for kun e-bøger og Biblos egne
  filtre.
- **Lån og reservér** på dit rigtige lånerkort. Reservationer viser, når de er
  klar til lån.
- **Prøv** en gratis smagsprøve på enhver e-bog, direkte i KOReader.
- **Beskyttede e-bogslån** (eksperimentelt): hent et e-bogslån, og læs det i
  KOReader eller Kindle-appen. KOReader-udgivelser med det nye ZIP-format
  indeholder nøglen til læsetjenesten. Den selvstændige Kindle-forhåndsvisning
  og lokale builds kræver særskilt [opsætning](lib/README.md#protected-reading).
- **Din konto**: lån med den resterende lånekvote, fornyelse, huskeliste,
  beskeder fra biblioteket, kontaktoplysninger og påmindelser.
- **Delte e-bogslæsere**: flere personer kan logge ind på samme enhed. Listerne
  viser, hvis lån er hvis, og ved lån bliver du spurgt, hvilket kort der skal
  bruges.
- **Dansk og engelsk**, efter enhedens sprog.

Log ind med dit lånerkort og din pinkode, som i Biblo-appen. Alle 101
biblioteker i Biblo understøttes.

## Kom i gang

| Enhed | Brug | Status |
|---|---|---|
| **Kobo** med KOReader | [KOReader-plugin](koreader/README.md) | Virker |
| **Kindle** med KOReader (jailbroken) | [KOReader-plugin](koreader/README.md) | Bygger og består emulerede tests; endnu ikke prøvet på en enhed |
| **Kindle**, selvstændig app (jailbroken) | [Biblo til Kindle](kindle/README.md) | Kører som forhåndsvisning på en computer; byggeriet til selve enheden mangler |
| KOReader på **computeren** | [KOReader-plugin](koreader/README.md) | Virker |
| **AI-assistenter** (Claude og andre MCP-klienter) | [biblo-mcp](mcp/README.md) | Virker |

Pluginet indeholder et kompileret bibliotek, så hent den udgave, der passer
til din enhed, fra den [nyeste udgivelse](https://github.com/xdHampus/dk-library-reader/releases/latest):

| Enhed | Fil |
|---|---|
| Kobo | `dk-library-reader-koreader-kobo-<version>.zip` |
| Kindle, firmware 5.16.3 og nyere | `dk-library-reader-koreader-kindlehf-<version>.zip` |
| Kindle, ældre firmware | `dk-library-reader-koreader-kindlepw2-<version>.zip` |

Hvis ZIP-filen indeholder `plugins/` og `settings/`, skal du pakke begge
mapper ud i KOReaders installationsmappe (`.adds/koreader/` på Kobo,
`koreader/` på Kindle). Nøglen til læsetjenesten ligger i `settings/`.
Med v0.4.0 skal du kopiere `biblo.koplugin` til KOReaders `plugins/`-mappe
og følge vejledningen til beskyttet læsning ovenfor.

Eller byg den selv fra roden af repositoriet:

```sh
# Kobo
nix build .#kobo
scp -r result/biblo.koplugin kobo:/mnt/onboard/.adds/koreader/plugins/

# Kindle med KOReader (tilsluttet med USB): kindlehf til firmware 5.16.3
# og nyere, kindlepw2 til ældre firmware
nix build .#kindlehf
cp -rL result/biblo.koplugin /mnt/kindle/koreader/plugins/
```

Genstart KOReader, og åbn **Biblo** fra hovedmenuens søgefane. Se
[pluginets README](koreader/README.md) (på engelsk) for detaljer.

## Skærmbilleder

<table>
  <tr>
    <td><img src="koreader/docs/screenshots/da/account.png" width="260" alt="Konto"></td>
    <td><img src="kindle/docs/screenshots/da/home.png" width="260" alt="Kindle: forsiden"></td>
    <td><img src="kindle/docs/screenshots/da/title.png" width="260" alt="Kindle: en titel"></td>
  </tr>
  <tr>
    <td align="center"><sub>Kontoen</sub></td>
    <td align="center"><sub>Kindle-appen: forsiden</sub></td>
    <td align="center"><sub>Kindle-appen: en titel</sub></td>
  </tr>
</table>

<sub>KOReaders emulator i Kobo Libra-størrelse og Kindle-appen i
Paperwhite-størrelse. Katalogdata er rigtige data fra Biblo; lånerne er
demokonti.</sub>

## For udviklere

| Mappe | Hvad det er |
|---|---|
| [`lib/`](lib/README.md) | **libbiblo**, en C++-klient til Biblos API, som også kan bruges fra Lua. |
| [`koreader/`](koreader/README.md) | **biblo.koplugin**, KOReader-pluginet. |
| [`kindle/`](kindle/README.md) | **Biblo til Kindle**, en selvstændig GTK 2-app til jailbrokne Kindles. |
| [`mcp/`](mcp/README.md) | **biblo-mcp**, en MCP-server til AI-assistenter. |
| [`docs/api.md`](docs/api.md) | API-referencen (på engelsk). |

Se den [engelske README](README.md#for-developers) for byggekommandoer.

## Tak

Byggeriet af KOReader til Kindle er lavet af tblum, fra
[ereolenWrapper#28](https://github.com/xdHampus/ereolenWrapper/pull/28).
Projektet fortsætter de tidligere eReolen-projekter og bevarer deres historik.

## Licens

[MIT](LICENSE). Licensen dækker projektets kode og dokumentation. Den dækker
ikke katalogdata optaget i `lib/mock/` (beskrivelser og omslagslinks tilhører
forlagene og DBC), bogomslagene på skærmbillederne eller Biblo-appens
identifikatorer i `lib/src/appid.h`.

Dette er et uafhængigt projekt, som hverken er lavet af eller tilknyttet
Det Digitale Folkebibliotek eller Biblo.
