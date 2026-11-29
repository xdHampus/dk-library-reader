# Biblo backend API reference

Reverse-engineered from Biblo for Android, `dk.detdigitalefolkebibliotek.biblo` v1.3.1 (versionCode 61). Some of it is confirmed by read-only anonymous requests to production on 2026-11-18; those responses are saved in `fixtures/`.

Provenance tags used below:
- **[code]**: read from the decompiled app.
- **[live]**: seen in a production response.
- **[inferred]**: a reasoned guess. Verify it before relying on it.

The REST routes below cover account and catalogue access. See
[E-book delivery](#e-book-delivery) for the reader connection inferred from
the Android app. Audiobook delivery is out of scope.

---

## 1. Hosts

| | URL | Source |
|---|---|---|
| Production API | `https://api.detdigitalefolkebibliotek.dk/` | `defpackage/ya7.java`, `defpackage/s32.java` (`eu.a == true` selects prod; the release build sets it true) |
| Staging API | `https://staging.api.detdigitalefolkebibliotek.dk/` | same |
| Login (Adgangsplatformen) | `https://login.bib.dk` | `biblioApplication.java` (`eu.g`) |

Every path below is relative to the API base and starts with `v1/`. The API is JSON (`application/json`), serialised with kotlinx-serialization. Server responses carry `vary: x-app-type`, and catalogue/content responses carry `cache-control: max-age=3600` (work detail: `private, max-age=3600`) and weak ETags **[live]**.

## 2. Required headers (every request)

OkHttp interceptors `defpackage/mu4.java` (main API client) and `defpackage/sa7.java` / `ta7.java` (auth client) add these headers to every request **[code]**:

| Header | Value | Notes |
|---|---|---|
| `x-app` | `Android/1.3.1` | `"Android/" + eu.c`. `eu.c` is the version name cut down to `^\d+\.\d+\.\d+`. Server-validated: a missing or bad value gives 400 `Wrong or missing app header` **[live]**. |
| `x-app-type` | `biblo` | `eu.f` (`"biblo://"`) with `://` stripped. Server-validated. Some endpoints accept only `mybiblo` (see §6). |
| `x-installation-id` | per-install ID, ≥10 chars | `eu.h`, a per-install UUID-like string. The server only checks length (`Too small: expected string to have >=10 characters`) **[live]**. A random UUID v4 per client install works **[live]**. |
| `x-api-key` | static app key | `eu.i`, set in `biblioApplication.java` (around line 196). The same constant ships in every APK; it is not a user credential. Without it the server returns 401 `{"id":4101,"type":"UNAUTHORIZED","message":"Missing API key"}` **[live]**. The value is not copied into this document; read it from the source. |
| `user-agent` | `""` (empty string) | The app overwrites OkHttp's UA with an empty string. The server accepted a normal browser UA **[live]**. |
| `Authorization` | `Bearer <access_token>` | Only when signed in (see §3). |

The app sets no `Accept-Language` header; responses come back in Danish. An `accept: application/json` header was sent in the live checks and is harmless.

When signed in, the main client adds `Authorization: Bearer <access_token>`. The stored string is literally `token_type + " " + access_token`, and `token_type` is always `Bearer` (`defpackage/so0.java#d`, `v80` enum `{Bearer}`). When signed out, the app sends the same headers with no `Authorization`.

## 3. Authentication (Adgangsplatformen OAuth2 via the Biblo backend)

### 3.1 Config object

`defpackage/ra7.java` (`OAuthConfig`) is built in `defpackage/s32.java` (~line 187) **[code]**:

| Field | Value |
|---|---|
| baseUrl | `https://login.bib.dk` |
| authorizeEndpoint | `/oauth/authorize` |
| tokenEndpoint | `/oauth/token` (declared but not used directly; the app exchanges the code through the Biblo backend) |
| redirectUri | `biblo://` |
| clientId | `204936c7-d008-4d90-884b-0134a9918c3d` (`eu.d`) |
| clientSecret | `eu.e` in `biblioApplication.java`, a 64-hex-char constant embedded in the APK. Only used as HTTP Basic credentials towards the Biblo backend's `v1/auth/*` endpoints. Not reproduced here. |
| extraParams | `force_login=1` |

### 3.2 Authorize request (in the browser / Custom Tab)

Built in `defpackage/wd5.java` (~line 475) **[code]**:

```
GET https://login.bib.dk/oauth/authorize
    ?response_type=code
    &client_id=204936c7-d008-4d90-884b-0134a9918c3d
    &redirect_uri=biblo://
    &force_login=1
    &agency=<6-digit agencyId>              # selected library, e.g. 746100 (Odense)
    [&idp=unilogin_oidc]                    # only for the UniLogin (school) login type
```

- The app sends **no `scope` and no `state` / PKCE parameters** **[code]**. The parameter list is exactly the one above.
- **Library selection:** before login the user picks a library from `GET v1/agencies`, and its `id` is stored. At login it is passed as `agency=<id>` (`defpackage/k80.java` ~lines 200-215). The login type enum `x80` is `AUTHORIZATION_PLATFORM | UNI_LOGIN | UNKNOWN`:
  - `AUTHORIZATION_PLATFORM` sends `{agency}`.
  - Otherwise the app sends `{agency, idp: "unilogin_oidc"}`.
- The redirect comes back to `biblo://?code=<code>` (the app's intent filter). The app reads `code` and calls the backend.

### 3.3 Code exchange: `POST v1/auth/login`

Interface `defpackage/f80.java`. `AuthApi.java` is the same interface with the response erased **[code]**.

- Headers: §2 headers plus `Authorization: Basic base64(clientId:clientSecret)` (`sa7.java`: `Credentials.basic(ra7.e, ra7.f)`). There is no Bearer header on this client.
- Body: `application/x-www-form-urlencoded`, with fields `code=<code>` and `redirect_uri=biblo://`.
- Response: `AuthTokensDto` (`defpackage/w80.java`, serializer `s80`). This is a **bare object with no `data` wrapper**:

```json
{ "access_token": "string", "token_type": "Bearer", "expires_in": 3600, "refresh_token": "string" }
```

| key | type | required |
|---|---|---|
| `access_token` | string | yes |
| `token_type` | enum `{"Bearer"}` | yes |
| `expires_in` | int64 (seconds) | yes |
| `refresh_token` | string | yes (but see refresh below) |

> Correction to earlier notes: there is **no `idToken`**. The bearer token is `access_token`.

The app stores `accessToken = "Bearer " + access_token`, `expiresAt = now + expires_in` (epoch seconds), and `refreshToken` (proto `AuthPreferences`: `accessToken_`, `expiresAt_`, `refreshToken_`).

### 3.4 Refresh: `POST v1/auth/token-refresh`

- Same Basic-auth client as login.
- Body: form-encoded, field `refresh_token=<refresh_token>`.
- Response: the same `AuthTokensDto`. If the response's `refresh_token` is missing, the app keeps the old one (`so0.d`).
- When the app refreshes (`so0.e` / `so0.f`, `dja.java`):
  - **Proactively** when `expiresAt < now + 5 minutes`, checked before each request in `mu4`.
  - **Reactively** from the OkHttp `Authenticator` on a 401 to a request that carried a `Bearer` header. It force-refreshes once and retries; if the retry also gets 401 it gives up.
- If refresh fails with HTTP 400 or 401, the session is cleared (signed out).

### 3.5 Logout

- `POST v1/auth/logout`: Basic-auth client, JSON body `LogoutBodyDto`: `{"accessToken": "<raw access token, without the 'Bearer ' prefix>"}`. Response: empty (Unit).
- Then the browser is sent to `https://login.bib.dk/logout?access_token=<raw token>&redirect_uri=biblo://` (`wd5.java` ~line 1232).

### 3.6 Other auth-adjacent

- `POST v1/user/wdb-sdk/authorize` returns `{"data":{"wdbToken":"string"}}`
  (WeDoBooks reader SDK). Requires the signed-in patron.
- Firebase is used for crash reporting, remote config and messaging. It is not needed for the REST API.

### E-book delivery

The WeDoBooks Android SDK uses a separate Firebase project for the reader.
It signs in with the custom token from Biblo, lists the signed-in user's
active checkouts, and requests a download for a matching checkout. Biblo's
account loan ID and the reader checkout ID are separate identifiers.

The Android app downloads the protected EPUB into its app-specific
downloads directory. It wraps cached content keys with an RSA key in
Android Keystore; Colibrio decrypts resources as it reads them. The active
checkout query filters by patron, active status and end time. These are
observations from the app code, not verification of offline expiry,
hardware-backed key storage, or screenshot behavior.

Biblo selects Library mode in the WeDoBooks SDK. The downloader matches an
active Biblo e-book loan by ISBN against the signed-in user's active reader
checkouts in Firestore at `shared/application_data/loans`. It calls
`Streaming-ebook_file_link_v2` to get a signed link and a book key wrapped to
a new client key pair. The EPUB lists encrypted resources in its encryption
manifest. The reader downloads into memory and decodes individual text
sections for display.

Online caching seals the archive under a key derived from the fresh book key
and checkout. With offline reading enabled, the app encrypts the archive and
book key under a randomly generated account key and checks the last confirmed
expiry on each open. Both feature flags are disabled by default. The
downloader only reads existing checkouts. Download, text rendering, and
offline reopening were verified with an active loan in the desktop test
client.

## 4. Conventions

- **Envelope.** Nearly every response is `{"data": <payload>}`. Some also have a sibling `isExternal: boolean` (works/{id}, records/{id}). All wrapper fields are optional in the DTOs. Exception: `v1/auth/*` returns bare objects.
- **Nullability.** Tables in §8 have a `required` column:
  - `optional` means the key may be absent. The DTO has a default.
  - `| null` means an explicit `null` is allowed.

  Production does send explicit `null`s (for example `"description": null` in content elements) **[live]**, so treat "absent" and "null" the same.
- **Unknown keys.** The server sends keys that are not in the v1.3.1 DTOs, for example `pincodeRules.maxLength` **[live]**. The app's JSON is lenient, so ignore unknown keys.
- **Lists in query strings.** Retrofit `List<String>` query params are sent as **repeated keys**: `?loanIds=a&loanIds=b`.
- **Date types.** `string(date-time)` is ISO-8601 with offset (Kotlin `OffsetDateTime`). `string(date)` is `YYYY-MM-DD`. `string(uuid)` and `string(uri)` are plain strings.
- **IDs.**
  - Agencies: 6-digit strings (`"746100"`).
  - Works: `work-of:<agency>-<base>:<localId>`, e.g. `work-of:870970-basis:07813414`.
  - Records (manifestations): `<agency>-<base>:<localId>`, e.g. `870970-basis:38584286`.
  - Series IDs: 64-hex strings.
  - Content IDs: UUIDs.

  IDs contain `:`. The app passes them unescaped in the path, and production accepts that **[live]**.
- **Errors** use `AppErrorResponseDto` **[code+live]**:

```json
{ "id": 4103, "type": "UNAUTHORIZED", "message": "Missing bearer token" }
```

`type` is one of `VALIDATION | NOT_FOUND | UNAUTHORIZED | FORBIDDEN | INTERNAL | UNPROCESSABLE | BAD_GATEWAY | SERVICE_UNAVAILABLE`. Error ids seen live:

| id | HTTP | type | message |
|---|---|---|---|
| 1000 | 400 | VALIDATION | missing or invalid app headers (multi-line zod-style message) |
| 4101 | 401 | UNAUTHORIZED | `Missing API key` |
| 4103 | 401 | UNAUTHORIZED | `Missing bearer token` |
| 4205 | 403 | FORBIDDEN | `This endpoint is available to app-type(s): mybiblo. Received: biblo.` |

- **Links (`LinkDto`).** Many responses embed `{"url": "/v1/agencies/746100/...", "type": ..., "title": ...}`. `url` is an **API path** relative to the host, with the agency ID baked in. The app GETs it as-is via `WorkExtendedApi.getRelatedWorks(@Url)`, whose response type is `{"data":[WorkLightDto]}`. See §5.4 for which link type points where.

## 5. Endpoints

Legend:
- **Auth.** `anon` means it works with the §2 headers and no token (verified live unless marked). `token` means a Bearer token is needed (401 `Missing bearer token` when absent, live-verified where noted).
- **Fixture.** The file in `fixtures/` with a real response.
- Interface files are in `dk/detdigitalefolkebibliotek/biblioApp/common/data/network/`. DTO classes are in `defpackage/`. DTO schemas are in §8.

### 5.1 Global / agencies

| Method | Path | Params | Response | Auth | Fixture |
|---|---|---|---|---|---|
| GET | `v1/config` | — | `{data: GlobalConfigDto}` (`t6b`) | anon | `config.json` |
| GET | `v1/agencies` | — | `{data: [AgencyDto]}` (`q6b`). 101 agencies live. | anon | `agencies.json` (trimmed to 6) |
| GET | `v1/agencies/{agencyId}` | path `agencyId` | `{data: AgencyDto}` (`g5b`) | anon | `agency-746100.json` |
| GET | `v1/agencies/{agencyId}/configuration` | path | `{data: AgencyConfigurationDto}` (`o4b`) | anon | `agency-746100-configuration.json` |

**Odense Bibliotekerne = agencyId `746100`** **[live]** (`urlDomain` `www.odensebib.dk`).

### 5.2 Search

`SearchApi.java`. `q` is required (non-null in the Kotlin signature); everything else is optional.

**GET `v1/agencies/{agencyId}/search/works`.** Response `{data: WorkSearchResultDto}` (`e6b`) = `{hitcount: int, works: [WorkLightDto]}`. Auth: anon. Fixture: `search-works-orwell.json` (`q=orwell&type=all&offset=0&limit=5` → hitcount 39).

| Query param | Type | Notes |
|---|---|---|
| `q` | string | required |
| `type` | enum `all \| subject \| creator \| title` | `v79` |
| `offset` | number | BigDecimal in the app (integer) |
| `limit` | number | integer |
| facet filters (all `List<String>`, repeated keys) | | `accessTypes`, `age`, `ageRange`, `branchId`, `canAlwaysBeLoaned`, `childrenOrAdults`, `creators`, `department`, `dk5`, `fictionNonfiction`, `fictionalCharacters`, `gamePlatform`, `generalAudience`, `genreAndForm`, `letRange`, `libraryRecommendation`, `lixRange`, `location`, `mainLanguages`, `materialTypesGeneral`, `materialTypesSpecific`, `status`, `subjects`, `sublocation`, `workTypes`, `year`. Values are facet `key`s from `search/facets`. |

**GET `v1/agencies/{agencyId}/search/facets`.** Response `{data: FacetsDto}` (`y5b`) = `{facets: [{id, name, values: [{key, term}]}]}`. Each facet `id` equals the filter query-param name used by `search/works` **[live]**. Auth: anon. Fixture: `search-facets-orwell.json` (values trimmed to 3).
- Query: `q` (required), `type` (enum `all|subject|creator|title`, `t79`), `valuesLimit` (number), plus the same 26 facet filter lists.
- Live example: Biblo's index is digital-only. `accessTypes` returned only `ONLINE` / `Digital`, and `fictionNonfiction` keys are `FICTION` / `NONFICTION`.

**GET `v1/agencies/{agencyId}/search/suggest?q=`.** Response `{data: [LinkDto]}` (`b6b`). Every item has `type: "SEARCH_SUGGESTION"` and `url` = a ready-made `search/works?q=...&type=creator|subject|title` path **[live]**. Auth: anon. Fixture: `search-suggest-orwell.json`.

**GET `v1/agencies/{agencyId}/search/query?author=...` / `?narrator=...`.** **Not in the Retrofit interfaces.** It appears only as `LinkDto.url` (types `AUTHOR` and `NARRATOR`) in `WorkDto.related`. Response: `{data: [WorkLightDto]}`, a plain array with no hitcount or paging seen (10 items live) **[live]**. Auth: anon. Fixture: `search-query-author.json` (trimmed).

### 5.3 Works, records, series

**GET `v1/agencies/{agencyId}/works/{workId}`.** Response `{data: WorkDto, isExternal?: bool}` (`h6b`). Auth: anon. Fixture: `work-detail.json` (`variations` trimmed to 2).

**GET `v1/agencies/{agencyId}/works/{workId}/material-type-status`.** Response `{data: [MaterialTypeOverviewDto]}` (`k6b`). This is per-format availability (`available`, `reservable`, `source: web|digital|physical`, `blueTitle`). Auth: anon (as an anonymous user). Fixture: `work-material-type-status.json`.

**GET `v1/agencies/{agencyId}/works/{workId}/recommendations`.** Response `{data: [WorkLightDto]}` (`n6b`). Auth: anon. Fixture: `work-recommendations.json`.

**GET `v1/agencies/{agencyId}/works/{workId}/reviews`.** The response DTO was stripped from the app because nothing calls it. Live shape **[live]**:

```json
{"data":[{"reviewId":"150005-anmeld:80842","creators":["..."],"year":"2016","creationDate":"2016-06-13","externalLinks":[{"name":"litteratursiden.dk","url":"http://..."}]}]}
```

Auth: anon. Fixture: `work-reviews.json`.

**GET `v1/agencies/{agencyId}/records/{recordId}`.** Response `{data: RecordDto, isExternal?: bool}` (`p5b`). Auth: anon. Fixture: `record.json`.

**GET `v1/agencies/{agencyId}/records/status?recordIds=..&recordIds=..`.** Response `{data: [RecordStatusDto]}` (`v5b`). This is per-record loanability: `available`, `reservable`, `reservations`, `quotaReject{reason, nextLoanAvailableDate}`. Auth: anonymously it returns `{"data":[]}` **[live]**, so it is effectively patron-specific and needs a token **[inferred]**. Fixture: `records-status-anonymous.json`.

**GET `v1/agencies/{agencyId}/records/holdings?recordIds=..`.** Response `{data: [RecordHoldingsDto]}` (`m5b`). Physical holdings. Auth: **403 for `x-app-type: biblo`** ("available to app-type(s): mybiblo") **[live]**.

**GET `v1/agencies/{agencyId}/records/{recordId}/sample?format=epub|mp3`.** Response `{data: {sampleUrl: uri}}` (`s5b`). For mp3 the URL is a time-limited signed GCS URL on `encrypted-audiobooks-cdn.gcp.wedobooks.io/.../sample.mp3`. Auth: anon. Fixture: `record-sample-mp3.json`. The sample file itself was not fetched.

**GET `v1/agencies/{agencyId}/series/{seriesId}`.** Response type erased in the app (unused interface method). The app reaches series through the `SERIES` link and `getRelatedWorks`. Live: `{data: [WorkLightDto]}`, the other members of the series **[live]**. Note: the series' own work was not in the list for the 1984 example. Series metadata (title, member order) comes from `WorkDto.series[]` (`WorkSeriesDto` with `members[]`). Auth: anon. Fixture: `series.json` (trimmed).

**GET `v1/agencies/{agencyId}/materials/{materialId}/status`.** Response erased and the app never calls it. Not probed.

### 5.4 Editorial content (front page, category shelves)

`ContentApi.java`. All anon **[live]** unless noted.

| Method | Path | Response | Fixture |
|---|---|---|---|
| GET | `v1/agencies/{agencyId}/content/known-pages` | `{data: KnownPagesDto}` = `{explore: LinkDto, search: LinkDto, alwaysLoanable: LinkDto}` | `content-known-pages.json` |
| GET | `v1/agencies/{agencyId}/content/pages/{pageId}` | `{data: PageDto}` = `{title, subtitle?, image?, elements: [ElementDto]}` | `content-page-explore.json` (the "Opdag"/explore page) |
| GET | `v1/agencies/{agencyId}/content/pages/{pageId}/elements/{elementId}` | `{data: HydratedElementDto}` | not fetched (same shape as the category variant) |
| GET | `v1/agencies/{agencyId}/content/categories` | `{data: [CategoryDto]}` = `[{id, title, icon?, elements: [ElementDto]}]`. 29 categories, 157 KB live. | `content-categories.json` (trimmed to 3 categories / ≤8 elements) |
| GET | `v1/agencies/{agencyId}/content/categories/{categoryId}` | `{data: CategoryDto}` | not fetched (same item shape as the list) |
| GET | `v1/agencies/{agencyId}/content/categories/{categoryId}/elements/{elementId}` | `{data: HydratedElementDto}`, e.g. a material grid with `workResult: [WorkLightDto]` | `content-category-element-materialgrid.json` (workResult trimmed to 3) |

How the app's front page works **[code+live]**:
1. `known-pages` gives three entry points:
   - `explore`: `CONTENT_PAGE` → `content/pages/{uuid}`, the Explore tab.
   - `search`: `CONTENT_CATEGORIES_OVERVIEW` → `content/categories`, the browse grid on the Search tab.
   - `alwaysLoanable`: `CONTENT_PAGE`, the "Bøger, du altid kan låne" page, i.e. outside-quota titles.
2. A page or category holds a list of **light** `ElementDto`s. Most have only a `link` (`type: CONTENT_ELEMENT`, `url` = `.../elements/{elementId}`).
3. The client GETs each element link to get the **hydrated** version. Shelves get `workResult: [WorkLightDto]`; videos get `streamUrl`.
4. `AppContentElementNavSpotsManual.linkedPages` holds page UUIDs. Open them with `content/pages/{uuid}`.

`ElementDto` / `HydratedElementDto` are polymorphic, discriminated by the JSON key **`type`** (custom serializers `defpackage/py2.java` and `h35.java`). Unknown `type` values throw in the app, so a client should skip them. Mapping:

| `type` | light DTO | hydrated DTO |
|---|---|---|
| `AppContentElementMaterialGridAutomatic` | ElementMaterialGridAutomaticDto | HydratedMaterialGridAutomaticDto |
| `AppContentElementMaterialGridManual` | ElementMaterialGridManualDto | HydratedMaterialGridManualDto |
| `AppContentElementGoMaterialSliderAutomatic` | ElementGoMaterialSliderAutomaticDto | HydratedGoMaterialSliderAutomaticDto |
| `AppContentElementGoMaterialSliderManual` | ElementGoMaterialSliderManualDto | HydratedGoMaterialSliderManualDto |
| `AppContentElementRecommendation` | ElementRecommendationDto | HydratedRecommendationDto |
| `AppContentElementNavSpotsManual` | ElementNavSpotsManualDto | HydratedNavSpotsManualDto |
| `AppContentElementText` | ElementTextDto (`body` is HTML) | HydratedTextDto |
| `AppContentElementVideo` | ElementVideoDto | HydratedVideoDto |
| `AppContentElementVideoBundleAutomatic` | ElementVideoBundleAutomaticDto | HydratedVideoBundleAutomaticDto |
| `AppContentElementVideoBundleManual` | ElementVideoBundleManualDto | HydratedVideoBundleManualDto |
| `AppContentElementGoLinkbox` | ElementLinkBoxDto | HydratedLinkBoxDto |

`LinkDto.type` values and where each one points **[live]**:

| `type` | `url` points to | Response |
|---|---|---|
| `AUTHOR` | `search/query?author=...` | `{data:[WorkLight]}` |
| `NARRATOR` | `search/query?narrator=...` | `{data:[WorkLight]}` |
| `SERIES` | `series/{seriesId}` | `{data:[WorkLight]}` |
| `RECOMMENDATION` | `works/{id}/recommendations` | `{data:[WorkLight]}` |
| `SEARCH_SUGGESTION` | `search/works?q=..&type=..` | `{data: WorkSearchResult}` |
| `CONTENT_PAGE` | `content/pages/{id}` | |
| `CONTENT_CATEGORIES_OVERVIEW` | `content/categories` | |
| `CONTENT_ELEMENT` | `.../elements/{id}` | `HydratedElement` |

### 5.5 Account (patron), all need a token

`AccountApi`, `CustomAccountApi`, `LoansApi`, `ReservationsApi`, `ReservationsExtendedApi`, `QuotasApi`, `FeesApi`, `PincodeApi`. The `{agencyId}` path segment is the patron's library.

| Method | Path | Params / body | Response | Live |
|---|---|---|---|---|
| GET | `v1/agencies/{agencyId}/account` | — | `{data: AccountDto}` (`d3b`) | 401 without token |
| PATCH | `v1/agencies/{agencyId}/account` | JSON `UpdateAccountBodyDto` (`p0b`): `{receiveMessagesInApp?, email?: {address, receiveNotification?}, phone?: {number, receiveNotification?}, preferredPickupBranchId?}`. `CustomAccountApi.patchAccountRaw` sends a raw body, probably so it can send explicit nulls to clear fields **[inferred]**. | `{data: AccountDto}` | not called |
| PUT | `v1/agencies/{agencyId}/account/pincode` | JSON `{pincode: string, oldPincode: string}` (`p3b`) | empty | not called |
| GET | `v1/agencies/{agencyId}/account/loans` | — | `{data: [LoanDto]}` (`g3b`) | 401 without token |
| POST | `v1/agencies/{agencyId}/account/loans` | JSON `LoanRequestDto` (`k66`), an **anyOf** with no discriminator (`l66.java`): either `{"recordId": "870970-basis:..."}` (`LoanRequestAnyOfDto`, `g66`) or `{"materialId": "..."}` (`LoanRequestAnyOf1Dto`, `d66`) | `{data: LoanDto}` (`j3b`) | not called |
| POST | `v1/agencies/{agencyId}/account/loans/renew?loanIds=..&loanIds=..` | query list `loanIds` (no body) | `{data: [RenewedLoanDto]}` (`m3b`) = `[{loanDetails: LoanDto, renewalStatus: [string]}]` | not called |
| POST | `v1/agencies/{agencyId}/account/loans/return` | JSON `ReturnMaterialRequestDto` (`vw8`): `{materialId: string, branchId: string}` | erased (unused in the app). Looks physical-oriented (branchId). | not called |
| GET | `v1/agencies/{agencyId}/account/reservations` | — | `{data: [ReservationItemDto]}` (`z3b`) | 401 without token |
| POST | `v1/agencies/{agencyId}/account/reservations` | JSON `ReserveRequestDto` (`qt8`): `{recordIds: [string], pickupBranchId?, expiryInterval?: int (days, from agency configuration expiryIntervals[].value), periodical?: {volume?, number?, year?}}` | `{data: [ReservationItemDto]}` (`z3b`). `ReservationsExtendedApi.reserve` is the same call, keeping the raw Retrofit `Response` so it can read error bodies. | not called |
| PATCH | `v1/agencies/{agencyId}/account/reservations/{reservationId}` | JSON `ReservationChangeRequestDto` (`fs8`): `{pickupBranch?, expiryInterval?}` | `{data: ReservationItemDto}` (`c4b`) | not called |
| DELETE | `v1/agencies/{agencyId}/account/reservations?reservationIds=..` | query list | empty | not called |
| POST | `v1/agencies/{agencyId}/account/reservations/convert` | JSON `ConvertDigitalReservationsBodyDto` (`eq1`): `{claimIds: [string]}` (from `ReservationItemDto.claim.id`, for digital reservations that are `READY_FOR_PICKUP`) | `{data: [{reservationId, success, loanId?}]}` (`v3b`) | not called |
| GET | `v1/agencies/{agencyId}/account/quotas` | — | `{data: QuotaSummaryDto}` (`s3b`). Four `{audiobook:int, ebook:int}` blocks: total/remaining × loan/reservation. | not probed (token) |
| GET | `v1/agencies/{agencyId}/account/fees` | — | `{data: [FeeDto]}` (`a3b`) | not probed (token) |

### 5.6 User-scoped (`v1/user/*`), all need a token

| Method | Path | Params / body | Response | Live |
|---|---|---|---|---|
| GET | `v1/user/favorites` | — | `{data: [WorkDto]}` (`w6b`), full WorkDto | 401 without token |
| PUT | `v1/user/favorites` | JSON `{workId: string}` (`z6b`) | empty | not called |
| DELETE | `v1/user/favorites/{workId}` | path | empty | not called |
| GET | `v1/user/messages` | — | `MessagesResponseDto` (`xt6`) = `{data: {messages: [{id: uuid, title, body, contentPath, created: date-time, seen: bool}]}}` | not probed |
| PUT | `v1/user/messages/{messageId}/mark-as-seen` | path uuid | empty | not called |
| DELETE | `v1/user/messages?messageIds=..` | query list of uuid | empty | not called |
| POST | `v1/user/device` | JSON `{pushToken: string}` (`qn8`), the FCM push token | empty | not called |
| HEAD | `v1/user/device` | — (`@nt4` = HEAD). Checks whether the device is registered. | empty | not called |
| DELETE | `v1/user/device` | — | empty | not called |
| POST | `v1/user/wdb-sdk/authorize` | — | `{data: {wdbToken}}`. See [E-book delivery](#e-book-delivery). | not called |

### 5.7 Branches, opening hours, events (lower priority)

**Live: `branches` and `openstatus` return 403 for `x-app-type: biblo`** ("available to app-type(s): mybiblo"). These belong to Mit Biblo, the sibling app for physical libraries. The Biblo app ships the interfaces but cannot use them. The other endpoints in this group were not probed.

| Method | Path | Params | Response |
|---|---|---|---|
| GET | `v1/agencies/{agencyId}/branches` | — | `{data: [BranchDto]}` (`l4b`). 403 for biblo **[live]**. |
| GET | `v1/agencies/{agencyId}/branches/{branchId}` | — | `{data: BranchDto}` (`i4b`) |
| GET | `v1/agencies/{agencyId}/openstatus` | — | `{data: {statusList: [BranchOpenStatusDto]}}` (`j5b`). 403 for biblo **[live]**. |
| GET | `v1/agencies/{agencyId}/openinghours` | — | erased (unused) |
| GET | `v1/agencies/{agencyId}/branches/{branchId}/openinghours` | query `from`, `to` (strings, presumably dates) | erased (unused) |
| GET | `v1/agencies/{agencyId}/events` | query `from`, `to` | `{data: [EventDto]}` (`f4b`) |
| GET | `v1/agencies/{agencyId}/branches/{branchId}/events` | query `from`, `to` | `{data: [EventDto]}` (`f4b`) |

### 5.8 Service endpoints (server-to-server, not for clients)

These are generated into the client, but they are webhooks:
- `POST v1/service/notifications/cicero/send`, body `CiceroNotificationBodyDto`.
- `POST v1/service/notifications/wdb/send`, body `WdbWebhookEnvelopeDto`.

Ignore them.

## 6. Anonymous access summary (live, 2026-11-18, x-app-type `biblo`)

| Works anonymously (200) | Needs Bearer token (401 `Missing bearer token`) | Forbidden for `biblo` app type (403, `mybiblo` only) |
|---|---|---|
| `config`; `agencies`; `agencies/{id}`; `agencies/{id}/configuration`; `search/works`; `search/suggest`; `search/facets`; `search/query`; `works/{id}`; `works/{id}/material-type-status`; `works/{id}/recommendations`; `works/{id}/reviews`; `records/{id}`; `records/{id}/sample`; `series/{id}`; `content/known-pages`; `content/pages/{id}`; `content/categories`; `content/categories/{c}/elements/{e}`. `records/status` returns 200 but an empty `data` without a token. | `account`; `account/loans`; `account/reservations`; `user/favorites` (probed). By the same design: `account/quotas`, `account/fees`, `user/messages`, `user/device`, every write. | `records/holdings`; `branches`; `openstatus` (probed). Probably also `branches/{id}`, `openinghours`, `events` **[inferred]**. |

All of these still need the four §2 headers (`x-app`, `x-app-type`, `x-installation-id`, `x-api-key`):
- Without the `x-app*` headers: 400.
- Without `x-api-key`: 401 `Missing API key`.

## 7. Covers and images

- **Work/record covers.** `coverUrl` comes back absolute and ready to use, served by DBC's FBI image service, e.g. `https://fbiinfo-present.dbc.dk/images/ZjQduvaOQSiqcDFWLl9nRg/960px!AUJ-IlGWPVT-...` **[live]**.
  - The app does no URL rewriting. No size/`px!` manipulation was found in the code; it loads `coverUrl` as-is.
  - The `960px` path segment looks like a size selector in DBC's image service, so other widths may work by swapping it **[inferred, untested]**.
  - `WorkLightDto.coverUrl` is non-optional. `WorkDto`/`RecordDto`/`LoanRecordDto` covers are optional, so handle missing ones.
  - Covers need no auth or API headers **[inferred]**.
- **Editorial images** (`CategoryDto.icon`, `PageDto.image`, video `thumbnailUrl`, link-box `image`) are absolute URLs on `https://delingstjenesten.dk/sites/default/files/...` **[live]**.
- **Agency logo:** `AgencyConfigurationPreferencesDto.municipalityLogoUrl`, an absolute URL on the library's own site.

## 8. DTO schemas

Generated from the kotlinx-serialization descriptors (`new oz7("…models.<Name>", …)` plus `.j("<key>", <optional>)`) and each serializer's `childSerializers()`:
- `required = optional` means the descriptor marks the key optional.
- `| null` means the child serializer is nullable.
- Enum literals are the wire values.
- `int` is a 32-bit Kotlin Int; `double` is used for money.
- The `V1…200ResponseDto` envelopes are summarised in §5 and also listed here.

Polymorphic types:
- `ElementDto` and `HydratedElementDto`: see §5.4, discriminator `type`.
- `LoanRequestDto`: see §5.5, untagged anyOf.

#### AccountDto
`defpackage/y5.java` (serializer `u5`)

| key | type | required |
|---|---|---|
| `accountType` | enum AccountType{UniLogin, AdgangsPlatformen} | yes |
| `name` | string \| null | optional |
| `email` | AccountEmailDto \| null | optional |
| `phoneNumber` | AccountPhoneNumberDto \| null | optional |
| `preferredPickupBranch` | AccountPreferredPickupBranchDto \| null | optional |

#### AccountEmailDto
`defpackage/b6.java` (serializer `z5`)

| key | type | required |
|---|---|---|
| `emailAddress` | string | yes |
| `receiveNotification` | boolean | yes |

#### AccountPhoneNumberDto
`defpackage/f6.java` (serializer `d6`)

| key | type | required |
|---|---|---|
| `phoneNumber` | string | yes |
| `receiveNotification` | boolean | yes |

#### AccountPreferredPickupBranchDto
`defpackage/i6.java` (serializer `g6`)

| key | type | required |
|---|---|---|
| `id` | string | yes |
| `name` | string | yes |

#### AddressDto
`defpackage/x8.java` (serializer `v8`)

| key | type | required |
|---|---|---|
| `street` | string | yes |
| `postalCode` | string | yes |
| `city` | string | yes |

#### AgencyConfigurationDto
`defpackage/ra.java` (serializer `pa`)

| key | type | required |
|---|---|---|
| `agencyId` | string | yes |
| `reservations` | AgencyConfigurationReservationsDto | yes |
| `preferences` | AgencyConfigurationPreferencesDto | yes |
| `fees` | AgencyConfigurationFeesDto | yes |
| `pincodeRules` | AgencyConfigurationPincodeRulesDto | yes |
| `features` | AgencyConfigurationFeaturesDto | yes |
| `loans` | AgencyConfigurationLoansDto \| null | optional |

#### AgencyConfigurationFeaturesDto
`defpackage/ua.java` (serializer `sa`)

| key | type | required |
|---|---|---|
| `scanAndLoan` | boolean | yes |

#### AgencyConfigurationFeesDto
`defpackage/xa.java` (serializer `va`)

| key | type | required |
|---|---|---|
| `informationUrl` | string \| null | yes |
| `paymentUrl` | string(uri) \| null | yes |
| `paymentButtonLabel` | string \| null | yes |

#### AgencyConfigurationLoansDto
`defpackage/ab.java` (serializer `ya`)

| key | type | required |
|---|---|---|
| `digitalLoanDuration` | DigitalTypeConfigDto | yes |

#### AgencyConfigurationPincodeRulesDto
`defpackage/db.java` (serializer `bb`)

| key | type | required |
|---|---|---|
| `pinLength` | int | yes |

#### AgencyConfigurationPreferencesDto
`defpackage/gb.java` (serializer `eb`)

| key | type | required |
|---|---|---|
| `municipalityLogoUrl` | string(uri) \| null | yes |

#### AgencyConfigurationReservationsDto
`defpackage/jb.java` (serializer `hb`)

| key | type | required |
|---|---|---|
| `expiryIntervals` | array<AgencyConfigurationReservationsExpiryIntervalsInnerDto> | yes |
| `defaultExpiryInterval` | AgencyConfigurationReservationsExpiryIntervalsInnerDto | yes |

#### AgencyConfigurationReservationsExpiryIntervalsInnerDto
`defpackage/mb.java` (serializer `kb`)

| key | type | required |
|---|---|---|
| `label` | string | yes |
| `value` | int | yes |

#### AgencyDto
`defpackage/pb.java` (serializer `nb`)

| key | type | required |
|---|---|---|
| `id` | string | yes |
| `name` | string | yes |
| `address` | AddressDto \| null | yes |
| `urlDomain` | string | yes |
| `phone` | string \| null | optional |
| `email` | string \| null | optional |

#### AgencyOpenStatusDto
`defpackage/tb.java` (serializer `rb`)

| key | type | required |
|---|---|---|
| `statusList` | array<BranchOpenStatusDto> | yes |

#### AppErrorResponseDto
`defpackage/tu.java` (serializer `pu`)

| key | type | required |
|---|---|---|
| `id` | int | yes |
| `type` | enum Type{VALIDATION, NOT_FOUND, UNAUTHORIZED, FORBIDDEN, INTERNAL, UNPROCESSABLE, BAD_GATEWAY, SERVICE_UNAVAILABLE} | yes |
| `message` | string | yes |

#### BranchDto
`defpackage/gu0.java` (serializer `eu0`)

| key | type | required |
|---|---|---|
| `id` | string | yes |
| `name` | string | yes |
| `address` | AddressDto \| null | yes |
| `phone` | string \| null | optional |
| `email` | string \| null | optional |

#### BranchOpenStatusDto
`defpackage/ku0.java` (serializer `iu0`)

| key | type | required |
|---|---|---|
| `branchId` | string | yes |
| `opens` | string(date-time) | yes |
| `closes` | string(date-time) | yes |
| `name` | string \| null | optional |

#### CategoryDto
`defpackage/h21.java` (serializer `f21`)

| key | type | required |
|---|---|---|
| `id` | string | yes |
| `title` | string | yes |
| `icon` | string(uri) \| null | yes |
| `elements` | array<ElementDto (polymorphic, see §5.4)> | yes |

#### CiceroNotificationBodyDto
`defpackage/q71.java` (serializer `o71`)

| key | type | required |
|---|---|---|
| `agency` | string | yes |
| `patronInformation` | CiceroNotificationBodyPatronInformationDto | yes |
| `notification` | CiceroNotificationBodyNotificationDto | yes |

#### CiceroNotificationBodyNotificationDto
`defpackage/t71.java` (serializer `r71`)

| key | type | required |
|---|---|---|
| `messageType` | string | yes |
| `subject` | string | yes |
| `content` | string | yes |

#### CiceroNotificationBodyPatronInformationDto
`defpackage/w71.java` (serializer `u71`)

| key | type | required |
|---|---|---|
| `patronId` | int | yes |

#### ConvertDigitalReservationsBodyDto
`defpackage/eq1.java` (serializer `cq1`)

| key | type | required |
|---|---|---|
| `claimIds` | array<string> | yes |

#### ConvertDigitalReservationsResponseDto
`defpackage/hq1.java` (serializer `fq1`)

| key | type | required |
|---|---|---|
| `reservationId` | string | yes |
| `success` | boolean | yes |
| `loanId` | string \| null | optional |

#### DigitalTypeConfigDto
`defpackage/bm2.java` (serializer `zl2`)

| key | type | required |
|---|---|---|
| `audiobook` | int | yes |
| `ebook` | int | yes |

#### ElementGoMaterialSliderAutomaticDto
`defpackage/uy2.java` (serializer `qy2`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementGoMaterialSliderAutomatic} | yes |
| `id` | string | yes |
| `title` | string | yes |
| `link` | LinkDto | yes |

#### ElementGoMaterialSliderManualDto
`defpackage/zy2.java` (serializer `vy2`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementGoMaterialSliderManual} | yes |
| `id` | string | yes |
| `title` | string | yes |
| `link` | LinkDto | yes |

#### ElementLinkBoxDto
`defpackage/ez2.java` (serializer `az2`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementGoLinkbox} | yes |
| `id` | string | yes |
| `title` | string | yes |
| `description` | string | yes |
| `color` | string \| null | yes |
| `image` | string \| null | yes |
| `contentId` | string | yes |

#### ElementMaterialGridAutomaticDto
`defpackage/lz2.java` (serializer `hz2`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementMaterialGridAutomatic} | yes |
| `id` | string | yes |
| `title` | string \| null | yes |
| `description` | string \| null | yes |
| `priorityMaterialType` | string \| null | yes |
| `link` | LinkDto | yes |

#### ElementMaterialGridManualDto
`defpackage/qz2.java` (serializer `mz2`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementMaterialGridManual} | yes |
| `id` | string | yes |
| `title` | string \| null | yes |
| `description` | string \| null | yes |
| `link` | LinkDto | yes |

#### ElementNavSpotsManualDto
`defpackage/vz2.java` (serializer `rz2`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementNavSpotsManual} | yes |
| `id` | string | yes |
| `linkedPages` | array<string(uuid)> | yes |

#### ElementRecommendationDto
`defpackage/a03.java` (serializer `wz2`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementRecommendation} | yes |
| `id` | string | yes |
| `imagePositionRight` | boolean | yes |
| `title` | string \| null | yes |
| `description` | string \| null | yes |
| `link` | LinkDto | yes |

#### ElementTextDto
`defpackage/f03.java` (serializer `b03`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementText} | yes |
| `id` | string | yes |
| `body` | string | yes |

#### ElementVideoBundleAutomaticDto
`defpackage/k03.java` (serializer `g03`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementVideoBundleAutomatic} | yes |
| `id` | string | yes |
| `title` | string | yes |
| `thumbnailUrl` | string | yes |
| `orientation` | enum VideoOrientationDto{HORIZONTAL, VERTICAL} | yes |
| `link` | LinkDto | yes |

#### ElementVideoBundleManualDto
`defpackage/p03.java` (serializer `l03`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementVideoBundleManual} | yes |
| `id` | string | yes |
| `title` | string | yes |
| `thumbnailUrl` | string | yes |
| `orientation` | enum VideoOrientationDto{HORIZONTAL, VERTICAL} | yes |
| `link` | LinkDto | yes |

#### ElementVideoDto
`defpackage/u03.java` (serializer `q03`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementVideo} | yes |
| `id` | string | yes |
| `title` | string \| null | yes |
| `thumbnailUrl` | string | yes |
| `orientation` | enum VideoOrientationDto{HORIZONTAL, VERTICAL} | yes |
| `link` | LinkDto | yes |

#### EventBranchDto
`defpackage/f63.java` (serializer `d63`)

| key | type | required |
|---|---|---|
| `id` | string | yes |

#### EventDto
`defpackage/m63.java` (serializer `k63`)

| key | type | required |
|---|---|---|
| `uuid` | string(uuid) | yes |
| `title` | string | yes |
| `description` | string | yes |
| `body` | string | yes |
| `url` | string(uri) | yes |
| `createdAt` | string(date-time) | yes |
| `updatedAt` | string(date-time) | yes |
| `state` | string | yes |
| `allDay` | boolean | yes |
| `duration` | EventDurationDto | yes |
| `branchRefs` | array<EventBranchDto> | yes |
| `address` | AddressDto \| null | yes |
| `categories` | array<string> | yes |
| `tags` | array<string> | yes |
| `partners` | array<string> | yes |
| `ticketCategories` | array<EventTicketCategoryDto> | yes |
| `seriesId` | string(uuid) | yes |
| `screenNames` | array<string> | yes |
| `imageUrl` | string(uri) \| null | optional |
| `teaserImageUrl` | string(uri) \| null | optional |
| `locationType` | string \| null | optional |
| `ticketCapacity` | int \| null | optional |
| `externalData` | EventExternalDataDto \| null | optional |

#### EventDurationDto
`defpackage/p63.java` (serializer `n63`)

| key | type | required |
|---|---|---|
| `start` | string(date-time) | yes |
| `end` | string(date-time) | yes |

#### EventExternalDataDto
`defpackage/t63.java` (serializer `r63`)

| key | type | required |
|---|---|---|
| `url` | string(uri) \| null | optional |
| `adminUrl` | string(uri) \| null | optional |

#### EventTicketCategoryDto
`defpackage/w73.java` (serializer `u73`)

| key | type | required |
|---|---|---|
| `uuid` | string(uuid) | yes |
| `title` | string | yes |
| `price` | EventTicketCategoryPriceDto | yes |

#### EventTicketCategoryPriceDto
`defpackage/a83.java` (serializer `y73`)

| key | type | required |
|---|---|---|
| `currency` | string | yes |
| `value` | double | yes |

#### FacetDto
`defpackage/wc3.java` (serializer `uc3`)

| key | type | required |
|---|---|---|
| `id` | string | yes |
| `name` | string | yes |
| `values` | array<FacetValueDto> | yes |

#### FacetValueDto
`defpackage/cd3.java` (serializer `ad3`)

| key | type | required |
|---|---|---|
| `key` | string | yes |
| `term` | string | yes |

#### FacetsDto
`defpackage/fd3.java` (serializer `dd3`)

| key | type | required |
|---|---|---|
| `facets` | array<FacetDto> | yes |

#### FeeDto
`defpackage/p54.java` (serializer `n54`)

| key | type | required |
|---|---|---|
| `feeId` | string | yes |
| `amountInDKK` | double | yes |
| `createdAt` | string(date) | yes |
| `reason` | string | yes |
| `type` | string | yes |
| `materials` | array<FeeMaterialDto> | yes |
| `dueDate` | string(date) \| null | optional |

#### FeeMaterialDto
`defpackage/t54.java` (serializer `r54`)

| key | type | required |
|---|---|---|
| `materialId` | string | yes |
| `record` | RecordDto | yes |

#### GlobalConfigDto
`defpackage/mq4.java` (serializer `kq4`)

| key | type | required |
|---|---|---|
| `supportId` | string | yes |

#### HydratedGoMaterialSliderAutomaticDto
`defpackage/m35.java` (serializer `i35`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementGoMaterialSliderAutomatic} | yes |
| `id` | string | yes |
| `title` | string | yes |
| `workResult` | array<WorkLightDto> | yes |

#### HydratedGoMaterialSliderManualDto
`defpackage/r35.java` (serializer `n35`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementGoMaterialSliderManual} | yes |
| `id` | string | yes |
| `title` | string | yes |
| `workResult` | array<WorkLightDto> | yes |

#### HydratedLinkBoxDto
`defpackage/w35.java` (serializer `s35`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementGoLinkbox} | yes |
| `id` | string | yes |
| `title` | string | yes |
| `description` | string | yes |
| `color` | string \| null | yes |
| `image` | string \| null | yes |
| `contentId` | string | yes |

#### HydratedMaterialGridAutomaticDto
`defpackage/c45.java` (serializer `y35`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementMaterialGridAutomatic} | yes |
| `id` | string | yes |
| `title` | string \| null | yes |
| `description` | string \| null | yes |
| `priorityMaterialType` | string \| null | yes |
| `workResult` | array<WorkLightDto> | yes |

#### HydratedMaterialGridManualDto
`defpackage/h45.java` (serializer `d45`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementMaterialGridManual} | yes |
| `id` | string | yes |
| `title` | string \| null | yes |
| `description` | string \| null | yes |
| `workResult` | array<WorkLightDto> | yes |

#### HydratedNavSpotsManualDto
`defpackage/m45.java` (serializer `i45`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementNavSpotsManual} | yes |
| `id` | string | yes |
| `linkedPages` | array<string(uuid)> | yes |

#### HydratedRecommendationDto
`defpackage/r45.java` (serializer `n45`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementRecommendation} | yes |
| `id` | string | yes |
| `imagePositionRight` | boolean | yes |
| `title` | string \| null | yes |
| `description` | string \| null | yes |
| `workResult` | array<WorkLightDto> | yes |

#### HydratedTextDto
`defpackage/w45.java` (serializer `s45`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementText} | yes |
| `id` | string | yes |
| `body` | string | yes |

#### HydratedVideoBundleAutomaticDto
`defpackage/b55.java` (serializer `x45`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementVideoBundleAutomatic} | yes |
| `id` | string | yes |
| `title` | string | yes |
| `streamUrl` | string | yes |
| `orientation` | enum VideoOrientationDto{HORIZONTAL, VERTICAL} | yes |
| `workResult` | array<WorkLightDto> | yes |

#### HydratedVideoBundleManualDto
`defpackage/g55.java` (serializer `c55`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementVideoBundleManual} | yes |
| `id` | string | yes |
| `title` | string | yes |
| `streamUrl` | string | yes |
| `orientation` | enum VideoOrientationDto{HORIZONTAL, VERTICAL} | yes |
| `workResult` | array<WorkLightDto> | yes |

#### HydratedVideoDto
`defpackage/l55.java` (serializer `h55`)

| key | type | required |
|---|---|---|
| `type` | enum Type{AppContentElementVideo} | yes |
| `id` | string | yes |
| `title` | string \| null | yes |
| `streamUrl` | string | yes |
| `orientation` | enum VideoOrientationDto{HORIZONTAL, VERTICAL} | yes |

#### KnownPagesDto
`defpackage/gr5.java` (serializer `er5`)

| key | type | required |
|---|---|---|
| `explore` | LinkDto | yes |
| `search` | LinkDto | yes |
| `alwaysLoanable` | LinkDto | yes |

#### LinkDto
`defpackage/o26.java` (serializer `k26`)

| key | type | required |
|---|---|---|
| `url` | string | yes |
| `type` | enum Type{AUTHOR, SERIES, NARRATOR, RECOMMENDATION, SEARCH_SUGGESTION, CONTENT_PAGE, CONTENT_CATEGORIES_OVERVIEW, CONTENT_ELEMENT} | yes |
| `title` | string \| null | optional |

#### LoanDto
`defpackage/v56.java` (serializer `t56`)

| key | type | required |
|---|---|---|
| `id` | string | yes |
| `loanDate` | string(date-time) | yes |
| `dueDate` | string(date-time) | yes |
| `record` | LoanRecordDto | yes |
| `isRenewable` | boolean \| null | optional |

#### LoanRecordDto
`defpackage/z56.java` (serializer `x56`)

| key | type | required |
|---|---|---|
| `recordId` | string | yes |
| `workId` | string | yes |
| `title` | string | yes |
| `materialType` | MaterialTypeDto | yes |
| `blueTitle` | boolean | yes |
| `series` | boolean | yes |
| `coverUrl` | string \| null | optional |
| `author` | string \| null | optional |
| `publishYear` | string \| null | optional |
| `isbn` | string \| null | optional |
| `shelfmark` | string \| null | optional |

#### LoanRequestAnyOf1Dto
`defpackage/d66.java` (serializer `b66`)

| key | type | required |
|---|---|---|
| `materialId` | string | yes |

#### LoanRequestAnyOfDto
`defpackage/g66.java` (serializer `e66`)

| key | type | required |
|---|---|---|
| `recordId` | string | yes |

#### LogoutBodyDto
`defpackage/y86.java` (serializer `u86`)

| key | type | required |
|---|---|---|
| `accessToken` | string | yes |

#### MaterialTypeDto
`defpackage/mg6.java` (serializer `kg6`)

| key | type | required |
|---|---|---|
| `display` | string | yes |
| `displayWithPronoun` | string | yes |
| `category` | enum MaterialTypeCategoryDto{ARTICLES, AUDIO_BOOKS, AUDIO_BOOKS_ONLINE, BOARD_GAMES, BOOKS, BRAILLE, COMICS, COMPUTER_GAMES, EBOOKS, FILMS, IMAGE_MATERIALS, MUSIC, NEWSPAPER_JOURNALS, OTHER, PODCASTS, REVIEWS, SHEET_MUSIC, TV_SERIES} | yes |

#### MaterialTypeOverviewDto
`defpackage/pg6.java` (serializer `ng6`)

| key | type | required |
|---|---|---|
| `available` | boolean | yes |
| `reservable` | boolean | yes |
| `materialType` | MaterialTypeDto | yes |
| `source` | enum ContentSourceDto{web, digital, physical} | yes |
| `blueTitle` | boolean | yes |

#### MessagesResponseDataDto
`defpackage/rt6.java` (serializer `pt6`)

| key | type | required |
|---|---|---|
| `messages` | array<MessagesResponseDataMessagesInnerDto> | yes |

#### MessagesResponseDataMessagesInnerDto
`defpackage/ut6.java` (serializer `st6`)

| key | type | required |
|---|---|---|
| `id` | string(uuid) | yes |
| `title` | string | yes |
| `body` | string | yes |
| `contentPath` | string | yes |
| `created` | string(date-time) | yes |
| `seen` | boolean | yes |

#### MessagesResponseDto
`defpackage/xt6.java` (serializer `vt6`)

| key | type | required |
|---|---|---|
| `data` | MessagesResponseDataDto | yes |

#### PageDto
`defpackage/wj7.java` (serializer `uj7`)

| key | type | required |
|---|---|---|
| `title` | string | yes |
| `subtitle` | string \| null | yes |
| `image` | string \| null | yes |
| `elements` | array<ElementDto (polymorphic, see §5.4)> | yes |

#### PeriodicalDto
`defpackage/wr7.java` (serializer `ur7`)

| key | type | required |
|---|---|---|
| `displayText` | string | yes |
| `volume` | string \| null | optional |
| `number` | string \| null | optional |
| `year` | string \| null | optional |

#### QuotaSummaryDto
`defpackage/pb8.java` (serializer `nb8`)

| key | type | required |
|---|---|---|
| `totalLoanQuotas` | DigitalTypeConfigDto | yes |
| `totalReservationQuotas` | DigitalTypeConfigDto | yes |
| `remainingLoanQuotas` | DigitalTypeConfigDto | yes |
| `remainingReservationQuotas` | DigitalTypeConfigDto | yes |

#### RecordContributorsInnerDto
`defpackage/rj8.java` (serializer `pj8`)

| key | type | required |
|---|---|---|
| `name` | string | yes |
| `roles` | array<string> | yes |

#### RecordDto
`defpackage/uj8.java` (serializer `sj8`)

| key | type | required |
|---|---|---|
| `recordId` | string | yes |
| `workId` | string | yes |
| `title` | string | yes |
| `creators` | array<string> | yes |
| `languages` | array<string> | yes |
| `genre` | array<string> | yes |
| `blueTitle` | boolean | yes |
| `series` | boolean | yes |
| `publisher` | array<string> | yes |
| `materialType` | MaterialTypeDto | yes |
| `contributors` | array<RecordContributorsInnerDto> | yes |
| `audience` | array<string> | yes |
| `notes` | array<string> | yes |
| `source` | array<string> | yes |
| `coverUrl` | string \| null | optional |
| `edition` | string \| null | optional |
| `originalTitle` | string \| null | optional |
| `numberOfPages` | int \| null | optional |
| `isbn` | string \| null | optional |
| `year` | string \| null | optional |
| `shelfmark` | RecordShelfmarkDto \| null | optional |
| `extent` | string \| null | optional |
| `webAccess` | RecordWebAccessDto \| null | optional |

#### RecordHoldingItemBranchDto
`defpackage/ak8.java` (serializer `yj8`)

| key | type | required |
|---|---|---|
| `branchId` | string | yes |
| `title` | string | yes |

#### RecordHoldingItemDto
`defpackage/dk8.java` (serializer `bk8`)

| key | type | required |
|---|---|---|
| `branch` | RecordHoldingItemBranchDto | yes |
| `placement` | array<string> | yes |
| `availableMaterials` | int | yes |
| `materials` | array<RecordHoldingMaterialDto> | yes |

#### RecordHoldingMaterialDto
`defpackage/gk8.java` (serializer `ek8`)

| key | type | required |
|---|---|---|
| `itemNumber` | string | yes |
| `available` | boolean | yes |
| `periodical` | PeriodicalDto \| null | optional |

#### RecordHoldingsDto
`defpackage/kk8.java` (serializer `ik8`)

| key | type | required |
|---|---|---|
| `available` | boolean | yes |
| `reservable` | boolean | yes |
| `recordId` | string | yes |
| `availableMaterials` | int | yes |
| `holdings` | array<RecordHoldingItemDto> | yes |
| `reservations` | int \| null | optional |

#### RecordShelfmarkDto
`defpackage/pk8.java` (serializer `nk8`)

| key | type | required |
|---|---|---|
| `display` | string \| null | optional |
| `name` | string \| null | optional |
| `number` | string \| null | optional |

#### RecordStatusDto
`defpackage/uk8.java` (serializer `sk8`)

| key | type | required |
|---|---|---|
| `available` | boolean | yes |
| `reservable` | boolean | yes |
| `recordId` | string | yes |
| `blueTitle` | boolean | yes |
| `reservations` | int \| null | optional |
| `quotaReject` | RecordStatusQuotaRejectDto \| null | optional |

#### RecordStatusQuotaRejectDto
`defpackage/xk8.java` (serializer `vk8`)

| key | type | required |
|---|---|---|
| `reason` | string | yes |
| `nextLoanAvailableDate` | string(date-time) \| null | optional |

#### RecordWebAccessDto
`defpackage/al8.java` (serializer `yk8`)

| key | type | required |
|---|---|---|
| `hasAccess` | boolean | yes |
| `externalAccess` | RecordWebAccessExternalAccessDto \| null | optional |

#### RecordWebAccessExternalAccessDto
`defpackage/dl8.java` (serializer `bl8`)

| key | type | required |
|---|---|---|
| `url` | string | yes |
| `origin` | string | yes |

#### RegisterDeviceBodyDto
`defpackage/qn8.java` (serializer `on8`)

| key | type | required |
|---|---|---|
| `pushToken` | string | yes |

#### RenewedLoanDto
`defpackage/wq8.java` (serializer `uq8`)

| key | type | required |
|---|---|---|
| `loanDetails` | LoanDto | yes |
| `renewalStatus` | array<string> | yes |

#### ReservationChangeRequestDto
`defpackage/fs8.java` (serializer `ds8`)

| key | type | required |
|---|---|---|
| `pickupBranch` | string \| null | optional |
| `expiryInterval` | int \| null | optional |

#### ReservationItemClaimDto
`defpackage/ls8.java` (serializer `js8`)

| key | type | required |
|---|---|---|
| `id` | string | yes |
| `availableUntil` | string(date-time) | yes |

#### ReservationItemDigitalDto
`defpackage/os8.java` (serializer `ms8`)

| key | type | required |
|---|---|---|
| `loanDate` | string(date-time) | yes |

#### ReservationItemDto
`defpackage/rs8.java` (serializer `ps8`)

| key | type | required |
|---|---|---|
| `id` | string | yes |
| `reservationDate` | string(date-time) | yes |
| `state` | enum ReservationStateDto{READY_FOR_PICKUP, RESERVED} | yes |
| `details` | ReservationRecordDetailsDto | yes |
| `claim` | ReservationItemClaimDto \| null | optional |
| `digital` | ReservationItemDigitalDto \| null | optional |
| `physical` | ReservationItemPhysicalDto \| null | optional |

#### ReservationItemPhysicalDto
`defpackage/us8.java` (serializer `ss8`)

| key | type | required |
|---|---|---|
| `expiryDate` | string(date) | yes |
| `pickupBranch` | string | yes |
| `numberInQueue` | int \| null | optional |
| `periodical` | PeriodicalDto \| null | optional |

#### ReservationRecordDetailsDto
`defpackage/ys8.java` (serializer `ws8`)

| key | type | required |
|---|---|---|
| `recordId` | string | yes |
| `workId` | string | yes |
| `title` | string | yes |
| `materialType` | MaterialTypeDto | yes |
| `blueTitle` | boolean | yes |
| `coverUrl` | string \| null | optional |
| `author` | string \| null | optional |
| `publishYear` | string \| null | optional |

#### ReservePeriodicalRequestDto
`defpackage/nt8.java` (serializer `lt8`)

| key | type | required |
|---|---|---|
| `volume` | string \| null | optional |
| `number` | string \| null | optional |
| `year` | string \| null | optional |

#### ReserveRequestDto
`defpackage/qt8.java` (serializer `ot8`)

| key | type | required |
|---|---|---|
| `recordIds` | array<string> | yes |
| `pickupBranchId` | string \| null | optional |
| `expiryInterval` | int \| null | optional |
| `periodical` | ReservePeriodicalRequestDto \| null | optional |

#### ReturnMaterialRequestDto
`defpackage/vw8.java` (serializer `tw8`)

| key | type | required |
|---|---|---|
| `materialId` | string | yes |
| `branchId` | string | yes |

#### SampleDto
`defpackage/x19.java` (serializer `v19`)

| key | type | required |
|---|---|---|
| `sampleUrl` | string(uri) | yes |

#### SupportOpeningHourDto
`defpackage/o2a.java` (serializer `m2a`)

| key | type | required |
|---|---|---|
| `label` | string | yes |
| `hours` | string | yes |

#### UpdateAccountBodyDto
`defpackage/p0b.java` (serializer `n0b`)

| key | type | required |
|---|---|---|
| `receiveMessagesInApp` | boolean \| null | optional |
| `email` | UpdateAccountBodyEmailDto \| null | optional |
| `phone` | UpdateAccountBodyPhoneDto \| null | optional |
| `preferredPickupBranchId` | string \| null | optional |

#### UpdateAccountBodyEmailDto
`defpackage/s0b.java` (serializer `q0b`)

| key | type | required |
|---|---|---|
| `address` | string | yes |
| `receiveNotification` | boolean \| null | optional |

#### UpdateAccountBodyPhoneDto
`defpackage/v0b.java` (serializer `t0b`)

| key | type | required |
|---|---|---|
| `number` | string | yes |
| `receiveNotification` | boolean \| null | optional |

#### V1AgenciesAgencyIdAccountFeesGet200ResponseDto
`defpackage/a3b.java` (serializer `y2b`)

| key | type | required |
|---|---|---|
| `data` | array<FeeDto> \| null | optional |

#### V1AgenciesAgencyIdAccountGet200ResponseDto
`defpackage/d3b.java` (serializer `b3b`)

| key | type | required |
|---|---|---|
| `data` | AccountDto \| null | optional |

#### V1AgenciesAgencyIdAccountLoansGet200ResponseDto
`defpackage/g3b.java` (serializer `e3b`)

| key | type | required |
|---|---|---|
| `data` | array<LoanDto> \| null | optional |

#### V1AgenciesAgencyIdAccountLoansPost200ResponseDto
`defpackage/j3b.java` (serializer `h3b`)

| key | type | required |
|---|---|---|
| `data` | LoanDto \| null | optional |

#### V1AgenciesAgencyIdAccountLoansRenewPost200ResponseDto
`defpackage/m3b.java` (serializer `k3b`)

| key | type | required |
|---|---|---|
| `data` | array<RenewedLoanDto> \| null | optional |

#### V1AgenciesAgencyIdAccountPincodePutRequestDto
`defpackage/p3b.java` (serializer `n3b`)

| key | type | required |
|---|---|---|
| `pincode` | string | yes |
| `oldPincode` | string | yes |

#### V1AgenciesAgencyIdAccountQuotasGet200ResponseDto
`defpackage/s3b.java` (serializer `q3b`)

| key | type | required |
|---|---|---|
| `data` | QuotaSummaryDto \| null | optional |

#### V1AgenciesAgencyIdAccountReservationsConvertPost200ResponseDto
`defpackage/v3b.java` (serializer `t3b`)

| key | type | required |
|---|---|---|
| `data` | array<ConvertDigitalReservationsResponseDto> \| null | optional |

#### V1AgenciesAgencyIdAccountReservationsGet200ResponseDto
`defpackage/z3b.java` (serializer `x3b`)

| key | type | required |
|---|---|---|
| `data` | array<ReservationItemDto> \| null | optional |

#### V1AgenciesAgencyIdAccountReservationsReservationIdPatch200ResponseDto
`defpackage/c4b.java` (serializer `a4b`)

| key | type | required |
|---|---|---|
| `data` | ReservationItemDto \| null | optional |

#### V1AgenciesAgencyIdBranchesBranchIdEventsGet200ResponseDto
`defpackage/f4b.java` (serializer `d4b`)

| key | type | required |
|---|---|---|
| `data` | array<EventDto> \| null | optional |

#### V1AgenciesAgencyIdBranchesBranchIdGet200ResponseDto
`defpackage/i4b.java` (serializer `g4b`)

| key | type | required |
|---|---|---|
| `data` | BranchDto \| null | optional |

#### V1AgenciesAgencyIdBranchesGet200ResponseDto
`defpackage/l4b.java` (serializer `j4b`)

| key | type | required |
|---|---|---|
| `data` | array<BranchDto> \| null | optional |

#### V1AgenciesAgencyIdConfigurationGet200ResponseDto
`defpackage/o4b.java` (serializer `m4b`)

| key | type | required |
|---|---|---|
| `data` | AgencyConfigurationDto \| null | optional |

#### V1AgenciesAgencyIdContentCategoriesCategoryIdElementsElementIdGet200ResponseDto
`defpackage/r4b.java` (serializer `p4b`)

| key | type | required |
|---|---|---|
| `data` | HydratedElementDto (polymorphic, see §5.4) \| null | optional |

#### V1AgenciesAgencyIdContentCategoriesCategoryIdGet200ResponseDto
`defpackage/u4b.java` (serializer `s4b`)

| key | type | required |
|---|---|---|
| `data` | CategoryDto \| null | optional |

#### V1AgenciesAgencyIdContentCategoriesGet200ResponseDto
`defpackage/x4b.java` (serializer `v4b`)

| key | type | required |
|---|---|---|
| `data` | array<CategoryDto> \| null | optional |

#### V1AgenciesAgencyIdContentKnownPagesGet200ResponseDto
`defpackage/a5b.java` (serializer `y4b`)

| key | type | required |
|---|---|---|
| `data` | KnownPagesDto \| null | optional |

#### V1AgenciesAgencyIdContentPagesPageIdGet200ResponseDto
`defpackage/d5b.java` (serializer `b5b`)

| key | type | required |
|---|---|---|
| `data` | PageDto \| null | optional |

#### V1AgenciesAgencyIdGet200ResponseDto
`defpackage/g5b.java` (serializer `e5b`)

| key | type | required |
|---|---|---|
| `data` | AgencyDto \| null | optional |

#### V1AgenciesAgencyIdOpenstatusGet200ResponseDto
`defpackage/j5b.java` (serializer `h5b`)

| key | type | required |
|---|---|---|
| `data` | AgencyOpenStatusDto \| null | optional |

#### V1AgenciesAgencyIdRecordsHoldingsGet200ResponseDto
`defpackage/m5b.java` (serializer `k5b`)

| key | type | required |
|---|---|---|
| `data` | array<RecordHoldingsDto> \| null | optional |

#### V1AgenciesAgencyIdRecordsRecordIdGet200ResponseDto
`defpackage/p5b.java` (serializer `n5b`)

| key | type | required |
|---|---|---|
| `data` | RecordDto \| null | optional |
| `isExternal` | boolean \| null | optional |

#### V1AgenciesAgencyIdRecordsRecordIdSampleGet200ResponseDto
`defpackage/s5b.java` (serializer `q5b`)

| key | type | required |
|---|---|---|
| `data` | SampleDto \| null | optional |

#### V1AgenciesAgencyIdRecordsStatusGet200ResponseDto
`defpackage/v5b.java` (serializer `t5b`)

| key | type | required |
|---|---|---|
| `data` | array<RecordStatusDto> \| null | optional |

#### V1AgenciesAgencyIdSearchFacetsGet200ResponseDto
`defpackage/y5b.java` (serializer `w5b`)

| key | type | required |
|---|---|---|
| `data` | FacetsDto \| null | optional |

#### V1AgenciesAgencyIdSearchSuggestGet200ResponseDto
`defpackage/b6b.java` (serializer `z5b`)

| key | type | required |
|---|---|---|
| `data` | array<LinkDto> \| null | optional |

#### V1AgenciesAgencyIdSearchWorksGet200ResponseDto
`defpackage/e6b.java` (serializer `c6b`)

| key | type | required |
|---|---|---|
| `data` | WorkSearchResultDto \| null | optional |

#### V1AgenciesAgencyIdWorksWorkIdGet200ResponseDto
`defpackage/h6b.java` (serializer `f6b`)

| key | type | required |
|---|---|---|
| `data` | WorkDto \| null | optional |
| `isExternal` | boolean \| null | optional |

#### V1AgenciesAgencyIdWorksWorkIdMaterialTypeStatusGet200ResponseDto
`defpackage/k6b.java` (serializer `i6b`)

| key | type | required |
|---|---|---|
| `data` | array<MaterialTypeOverviewDto> \| null | optional |

#### V1AgenciesAgencyIdWorksWorkIdRecommendationsGet200ResponseDto
`defpackage/n6b.java` (serializer `l6b`)

| key | type | required |
|---|---|---|
| `data` | array<WorkLightDto> \| null | optional |

#### V1AgenciesGet200ResponseDto
`defpackage/q6b.java` (serializer `o6b`)

| key | type | required |
|---|---|---|
| `data` | array<AgencyDto> \| null | optional |

#### V1ConfigGet200ResponseDto
`defpackage/t6b.java` (serializer `r6b`)

| key | type | required |
|---|---|---|
| `data` | GlobalConfigDto \| null | optional |

#### V1UserFavoritesGet200ResponseDto
`defpackage/w6b.java` (serializer `u6b`)

| key | type | required |
|---|---|---|
| `data` | array<WorkDto> \| null | optional |

#### V1UserFavoritesPutRequestDto
`defpackage/z6b.java` (serializer `x6b`)

| key | type | required |
|---|---|---|
| `workId` | string | yes |

#### V1UserWdbSdkAuthorizePost200ResponseDto
`defpackage/c7b.java` (serializer `a7b`)

| key | type | required |
|---|---|---|
| `data` | WdbAuthorizeResponseDto \| null | optional |

#### WdbAuthorizeResponseDto
`defpackage/veb.java` (serializer `teb`)

| key | type | required |
|---|---|---|
| `wdbToken` | string | yes |

#### WdbWebhookEnvelopeDto
`defpackage/yjb.java` (serializer `wjb`)

| key | type | required |
|---|---|---|
| `type` | string | yes |
| `action` | string | yes |
| `data` | any(json) \| null | yes |

#### WorkDetailsDto
`defpackage/nob.java` (serializer `lob`)

| key | type | required |
|---|---|---|
| `languages` | array<string> | yes |
| `genre` | array<string> | yes |
| `contributors` | array<string> | yes |
| `edition` | string \| null | optional |
| `originalTitle` | string \| null | optional |
| `publisher` | string \| null | optional |
| `year` | string \| null | optional |
| `shelfmark` | RecordShelfmarkDto \| null | optional |
| `audience` | array<string> \| null | optional |
| `extent` | string \| null | optional |

#### WorkDto
`defpackage/apb.java` (serializer `yob`)

| key | type | required |
|---|---|---|
| `id` | string | yes |
| `title` | string | yes |
| `creators` | array<string> | yes |
| `materialTypes` | array<MaterialTypeDto> | yes |
| `details` | WorkDetailsDto | yes |
| `subjects` | array<string> | yes |
| `variations` | array<RecordDto> | yes |
| `coverUrl` | string(uri) \| null | optional |
| `abstract` | string \| null | optional |
| `fictionNonfiction` | string \| null | optional |
| `related` | array<LinkDto> \| null | optional |
| `series` | array<WorkSeriesDto> \| null | optional |

#### WorkLightDto
`defpackage/gpb.java` (serializer `epb`)

| key | type | required |
|---|---|---|
| `id` | string | yes |
| `title` | string | yes |
| `creators` | array<string> | yes |
| `coverUrl` | string(uri) | yes |
| `materialTypes` | array<MaterialTypeDto> | yes |
| `series` | array<WorkLightSeriesDto> | yes |
| `hasRecordWithBlueTitle` | boolean | optional |
| `workYear` | string \| null | optional |
| `publisher` | string \| null | optional |
| `shelfmark` | string \| null | optional |

#### WorkLightSeriesDto
`defpackage/kpb.java` (serializer `ipb`)

| key | type | required |
|---|---|---|
| `title` | string | yes |
| `numberInSeries` | string \| null | optional |

#### WorkSearchResultDto
`defpackage/tpb.java` (serializer `rpb`)

| key | type | required |
|---|---|---|
| `hitcount` | int | yes |
| `works` | array<WorkLightDto> | yes |

#### WorkSeriesDto
`defpackage/wpb.java` (serializer `upb`)

| key | type | required |
|---|---|---|
| `seriesId` | string | yes |
| `title` | string | yes |
| `members` | array<WorkSeriesMemberDto> | yes |
| `description` | string \| null | optional |
| `numberInSeries` | string \| null | optional |

#### WorkSeriesMemberDto
`defpackage/zpb.java` (serializer `xpb`)

| key | type | required |
|---|---|---|
| `workId` | string | yes |
| `title` | string | yes |
| `numberInSeries` | string \| null | optional |
| `coverUrl` | string(uri) \| null | optional |
