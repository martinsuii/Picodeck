# PicoDeck store

The site behind <https://pico.msuii.dev>: a public catalogue of approved apps
and themes, developer accounts, uploads and a moderation queue.

No npm dependencies. Node 22.13+ (24 LTS recommended) only, because it uses
the built-in `node:sqlite` and `node:crypto` modules; `node:sqlite` is
unflagged from 22.13/23.4. `package.json` records the minimum in `engines`.

## How it fits together

```
pico.msuii.dev
  /                         public catalogue (no account needed)
  /crash                    plaintext BSOD QR report decoder (no storage)
  /apps  /themes            listings
  /apps/:slug               details, versions, download
  /download/...             package download for browsers
  /login /register          accounts
  /upload /me               developers
  /admin /admin/users       reviewers and admins
  /assets/apps/index.txt    }
  /assets/apps/.../*.pap.000} served by nginx from disk
  /assets/themes/...        }
```

The PicoPad has no TLS and a 4 KB HTTP buffer, so the firmware downloads
packages over plain HTTP in 3 KB chunks. `lib/publish.js` writes those chunks
and the `index.txt` files whenever a moderator approves something. nginx
serves that tree directly; the Node process is never in the download path.

`GET /crash?d=<base64url>` decodes the compact register payload from a
PicoDeck BSOD QR code and serves it as `text/plain` with no database or login.
Other query parameters (for example `/crash?text=hello`) are echoed as plain
text.

`index.txt` keeps the original format, so the tree can also be exposed at
`assets.msuii.dev/picopadapps/` for firmware 1.0.0:

```
# id|version|size|url|name
hello|1.0|14014|hello/1.0/hello.pap|Hello
```

## API

`/api/v1` is a JSON API for scripts and external clients. Public reads need no
account. Developer writes use **HTTP Basic** with the same username and
password as the website login. Responses are JSON; public GET responses allow
cross-origin requests. The root endpoint `GET /api/v1` describes the routes.

| Endpoint | Auth | Purpose |
| --- | --- | --- |
| `GET /api/v1` | — | API index and endpoint description |
| `GET /api/v1/stats` | — | Public apps/themes/developer counts |
| `GET /api/v1/apps` | — | Latest approved apps |
| `GET /api/v1/apps/:slug` | — | App details and all approved versions |
| `GET /api/v1/themes` | — | Latest approved themes |
| `GET /api/v1/themes/:slug` | — | Theme details and all approved versions |
| `GET /api/v1/search?q=...` | — | Search apps and/or themes (`kind=app\|theme`) |
| `GET /api/v1/me` | Basic | Account and own upload statuses/reasons |
| `POST /api/v1/apps` | Basic | Submit an app package for review |
| `POST /api/v1/themes` | Basic | Submit a theme package for review |
| `GET /api/v1/admin/pending` | Basic reviewer/admin | Moderation queue |
| `POST /api/v1/admin/items/:id/approve` | Basic reviewer/admin | Approve and publish |
| `POST /api/v1/admin/items/:id/reject` | Basic reviewer/admin | Reject with a reason |

List and search endpoints accept `q`, `sort=name|newest|downloads`,
`limit=1..100` (default 50) and `offset`. Each catalogue item includes
`slug`, `name`, `version`, `summary`, `changelog`, `size`, `sha256`,
`downloads`, `published_at`, `download_url`, `asset_url`, `chunk_size` and
`chunk_count`. Detail endpoints also include a `versions` array.

Package uploads are JSON with standard base64 file data:

```sh
B64=$(base64 -w0 apps_sdk/examples/hello/hello.pap)
curl -u alice:password -H 'Content-Type: application/json' \
  -d "{\"slug\":\"hello\",\"version\":\"1.0\",\"name\":\"Hello\",\
\"summary\":\"Says hello.\",\"data\":\"$B64\"}" \
  https://pico.msuii.dev/api/v1/apps
```

Optional fields are `version`, `name`, `summary`, `changelog` and `sha256`
(the server rejects a mismatch). Uploads are capped at 2 MB and still enter
the moderation queue.

```sh
curl https://pico.msuii.dev/api/v1/apps
curl https://pico.msuii.dev/api/v1/apps/hello
curl 'https://pico.msuii.dev/api/v1/search?q=wifi'
curl -u alice:password https://pico.msuii.dev/api/v1/me
```

API requests are rate-limited with the `api_read` and `api_write` limits in
`lib/config.js`; failed Basic auth attempts share the login limits.

## Local run

```sh
cd storefront
PICO_DATA_DIR=/tmp/pico-data PICO_PORT=8787 node server.js
```

Open <http://127.0.0.1:8787>.

Create the first admin:

```sh
PICO_DATA_DIR=/tmp/pico-data node tools/create-admin.js admin
```

Seed packages that already exist:

```sh
PICO_DATA_DIR=/tmp/pico-data node tools/import.js app ../companion/store/hello.pap hello 1.0 Hello "Says hello."
PICO_DATA_DIR=/tmp/pico-data node tools/import.js theme ../themes/neon.thm neon 1.0 Neon "Cyan on black."
```

## Registration tokens

A token is created on the device: **FUN → Calculator → 789789**, enable
developer mode, then **SETTINGS → Credential manager → generate token**.

The device prints a token like
`PICO-DEV-4F2A91C0-7B3E55D8-11223344-55667788` (32 hex digits in four
groups). The token is an 8-byte random nonce followed by an 8-byte
HMAC-SHA256 tag over that nonce, keyed with the device key. The server
recomputes the tag, so random strings are rejected without a lookup; only
tokens that have already been used are stored. A token can be used once.

The server key comes from `PICO_TOKEN_KEY` (32 bytes, hex). It must match
`g_credKey` in `launcher/src/cred_app.cpp`. Change both when rotating it.

To mint a token without a device (testing):

```sh
node tools/mint-token.js
# or with a fixed nonce:
node tools/mint-token.js 0123456789abcdef
```

## OTA update mirror

On startup and every 15 minutes the server checks the latest GitHub release
(`PICO_OTA_REPO`, default `martinsuii/Picodeck`) and mirrors its
`PicoDeck-<version>-update.uf2` asset under the public asset tree:

```
assets/updates/index.txt
assets/updates/launcher-<version>.uf2
assets/updates/launcher-<version>.uf2.000   (3 KB chunks)
assets/updates/latest.json
```

nginx already serves `/assets/` over plain HTTP, so the PicoPad can read
`http://pico.msuii.dev/assets/updates/index.txt` without TLS. The launcher's
**SETTINGS → Update launcher** uses that index when no `update.uf2` is on the
SD card, then downloads the chunks with the same store client used for apps.

Environment variables: `PICO_OTA_REPO`, `PICO_OTA_REFRESH_MS` (milliseconds),
and optional `GITHUB_TOKEN` to avoid anonymous GitHub API rate limits.
Existing files are left in place if GitHub is unreachable.

## Deployment

0. You need Node **22.5 or newer**; older distributions ship 18. Installing
   the official build avoids the npm/native-dependency trap entirely:

   ```sh
   curl -fsSLo /tmp/node.tar.xz https://nodejs.org/dist/v22.23.5/node-v22.23.5-linux-x64.tar.xz
   mkdir -p /opt/node22
   tar -xJf /tmp/node.tar.xz -C /opt/node22 --strip-components=1
   /opt/node22/bin/node -v
   ```

1. Add the DNS record: `pico` A → the server, AAAA if it has IPv6.
2. Get a certificate: `certbot certonly --webroot -w /var/www/certbot -d pico.msuii.dev`
   (the HTTP-only vhost has to be live first: `nginx -t && systemctl reload nginx`).
3. Create the service user and directories:

   ```sh
   useradd --system --home /srv/pico --shell /usr/sbin/nologin pico
   mkdir -p /srv/pico /srv/pico/assets
   chown -R pico:pico /srv/pico
   ```

4. Copy the repository to `/opt/picodeck` (or just this folder to
   `/opt/picodeck/storefront`).
5. Install the systemd unit and nginx config:

   ```sh
   cp deploy/pico-store.service /etc/systemd/system/
   cp deploy/pico-proxy.conf /etc/nginx/
   cp deploy/nginx-pico.conf /etc/nginx/sites-available/pico.msuii.dev
   ln -s /etc/nginx/sites-available/pico.msuii.dev /etc/nginx/sites-enabled/
   systemctl daemon-reload && systemctl enable --now pico-store
   nginx -t && systemctl reload nginx
   ```

6. Add the legacy alias to the `assets.msuii.dev` server block so firmware
   1.0.0 keeps working (see the comment at the bottom of
   `deploy/nginx-pico.conf`). It must be an `alias`, not a redirect:

   ```nginx
   location ^~ /picopadapps/ {
       alias /srv/pico/assets/apps/;
       autoindex off;
       default_type application/octet-stream;
   }
   ```
7. `/assets/` must also be served on **port 80 without redirecting to https**,
   because the PicoPad only speaks plain HTTP. Both server blocks in
   `deploy/nginx-pico.conf` already do this; keep it that way.
7. Seed the admin account and the existing packages.

## Moderation

Reviewers and admins see `/admin`. Approving runs `publishAll()`, which is
also run on boot, so the public tree always matches the database. Rejecting
keeps the uploaded file but never publishes it; the reason is shown to the
uploader in `/me`.

Apps are raw ARM code that runs on other people's hardware. Always open a
package's `/admin/:id/inspect` page and check the file list before approving.

## Rate limits

`lib/ratelimit.js`, configured in `lib/config.js`:

| Action | Limit | Key |
| --- | --- | --- |
| Login failures | 5 / 15 min | username |
| Login failures | 20 / 15 min | IP |
| Registrations | 3 / hour | IP |
| Bad tokens | 10 / hour | IP |
| Uploads | 10 / day | account |
| Uploads | 30 / day | IP |

nginx adds a coarse per-IP limit in front (`deploy/nginx-pico.conf`). Counters
live in SQLite, so restarting the service does not reset a lockout.

## Notes

- `data/` is runtime state and is gitignored: `pico.db`, `uploads/`, `assets/`.
- Sessions are HttpOnly cookies; only their sha256 is stored. Changing the
  password at `/password` signs out every other session.
- Passwords are scrypt with a per-user salt.
- `PICO_TRUST_PROXY=1` makes the app read `X-Forwarded-For`; only enable it
  behind nginx.

## Docs pack assets

The PicoDeck **Docs** app downloads its self-extracting tutorial pack from
`http://pico.msuii.dev/assets/docs/index.txt`. Generate that folder from the
repository docs and copy it next to the app/theme assets:

```bash
python3 docs_src/pack_docs.py --out /srv/pico/assets/docs
```

The generated folder contains `index.txt`, `docs.pak` and the 3 KB
`docs.pak.NNN` chunks the launcher/app fetches. The pack includes a
**Developer codes** page as its last entry.
