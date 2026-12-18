# Microsoft-style sign-in on a custom server

Fjord can sign in to an authlib-injector server the way it signs in to Microsoft: a device code is shown, the user
approves it on the server's website, and the launcher then walks the usual Xbox / Minecraft services chain. No password
is typed into the launcher. The account is an ordinary authlib-injector account afterwards (same launch path, same skin
uploads); only the login and refresh steps differ.

In the launcher: `Accounts > Add Microsoft-style`. This page is what a server has to provide.

## Discovery

There is none: the base URL is always `<origin of the API root>/microsoft`. The user enters the server address, the
launcher follows `X-Authlib-Injector-API-Location` if present, takes the scheme and host (and port) of the API root, and
appends `/microsoft`. For `https://example.com/authlib-injector` that is `https://example.com/microsoft`.

A server that doesn't offer the feature (or has it turned off) has to answer the first request, the device code
request, with HTTP 404. The launcher then says "This server does not offer Microsoft-style sign-in".

## Endpoints

Each is the path of the real Microsoft endpoint, with its host replaced by the base URL. They are the `MS_*` constants
in `AccountData.cpp`.

| Microsoft endpoint | Path under the base URL | Request, and what the launcher needs back |
|---|---|---|
| `login.live.com/oauth20_connect.srf` | `/oauth20_connect.srf` | Form: `client_id`, `scope` (`service::user.auth.xboxlive.com::MBI_SSL`), `response_type=device_code`. JSON: `device_code`, `user_code`, `verification_uri`, `expires_in` (`interval` optional) |
| `login.live.com/oauth20_token.srf` | `/oauth20_token.srf` | Device grant: form `grant_type=urn:ietf:params:oauth:grant-type:device_code`, `device_code`, `client_id`. While waiting: HTTP 400 `{"error":"authorization_pending"}` (or `slow_down`). Success: `access_token`, `refresh_token`, `expires_in`. Refresh: form `grant_type=refresh_token`, `refresh_token`, `client_id`, `scope`; same success body |
| `user.auth.xboxlive.com/user/authenticate` | `/user/authenticate` | JSON, header `x-xbl-contract-version: 1`; `Properties.RpsTicket` is the `access_token` as is. Reply: `IssueInstant`, `NotAfter`, `Token`, `DisplayClaims.xui[0].uhs` |
| `xsts.auth.xboxlive.com/xsts/authorize` | `/xsts/authorize` | Called **twice**: `RelyingParty` is `http://xboxlive.com`, then `rp://api.minecraftservices.com/`. `Properties.UserTokens[0]` is the Xbox user token. Same reply shape; `uhs` has to be identical in all three replies, and every value in `xui[0]` has to be a string |
| `api.minecraftservices.com/launcher/login` | `/launcher/login` | JSON `{"xtoken":"XBL3.0 x=<uhs>;<xsts token>","platform":"PC_LAUNCHER"}`. Reply: `username`, `access_token`, `expires_in` |
| `.../entitlements/license?requestId=` | `/entitlements/license` | Bearer. `items` with names `game_minecraft` and `product_minecraft` (signatures aren't checked) |
| `.../minecraft/profile` | `/minecraft/profile` | Bearer. `id`, `name`, `skins` (an `ACTIVE` one with `id`, `url`, `variant`), `capes`. **404 = the account has no player yet** |
| | `/minecraft/profile/name/<name>/available` | Bearer. `{"status":"AVAILABLE"\|"DUPLICATE"\|"NOT_ALLOWED"}` |
| | `POST /minecraft/profile` | Bearer, `{"profileName":"..."}`. Creates the first player |

When the profile is a 404, Fjord's existing profile setup dialog asks for a name and uses the last two endpoints. The
launcher then refreshes the account, which runs the whole chain again.

`access_token` from `launcher/login` is what the game uses, so the server's `join` / `hasJoined` must accept it.
`expires_in` should be about 86400: the launcher refreshes accounts that have less than 12 hours left. A server that
invalidates the previous game token on every `launcher/login` is fine, since the launcher doesn't refresh an account
while a game is running with it.

### Errors

* Device flow errors: HTTP 400 with a JSON body (`error`, `error_description`).
* XSTS errors: HTTP 401 with `{"XErr": <number>}`. `2148916227` shows as "locked or banned by the administrator", any
  other number as a generic message with the number in it.
* Other HTTP errors fail the login and show the HTTP status.

## What the launcher stores

The five usual authlib-injector URLs, `customMicrosoftServerUrl`, the refresh token and the Xbox tokens. Older
`accounts.json` files load unchanged.
