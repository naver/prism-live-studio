# PRISM Live Studio for Windows

This source tree combines a pinned OBS Studio revision with the PRISM desktop overlay. It supports local scenes, recording and streaming to a server and stream key through OBS. The distributed Windows application also offers service-backed features. Its NAVER Cloud B2B integration is available in the commercial application.

## Build the Windows x64 application

Install Git, CMake 4.2 or newer, Visual Studio 2026 with Desktop development with C++, and Windows SDK 10.0.26100.0. Allow network access for the public OBS dependencies, Qt and Chromium Embedded Framework listed in the pinned OBS build specification. CMake also downloads the official FFTW 3.3.10 source archive, verifies its SHA-256 digest and builds it into the spectrum visualizer. The Windows Spout plugin builds its SDK from the checksum-verified public Spout2 2.007.009 sources.

In Windows Command Prompt, set `PRISM_SOURCE_REVISION` to the published tag or full commit ID for this release. Run the following command from the directory where you want the checkout. It fetches the pinned submodules only after the selected revision passes the `6.0.3.129` version check.

```cmd
git clone --no-checkout https://github.com/naver/prism-live-studio.git ^
  && cd prism-live-studio ^
  && git switch --detach "%PRISM_SOURCE_REVISION%" ^
  && powershell -NoProfile -Command "if ((Get-Content -Raw -ErrorAction Stop -LiteralPath 'build/windows/version.txt').Trim() -cne '6.0.3.129') { exit 1 }" ^
  && git submodule update --init --recursive
```

Configure from a clean checkout. The configure script applies the overlay patches to the OBS submodule, copies the PRISM themes, and generates a Visual Studio build directory. Compile it directly with CMake.

```cmd
build\windows\configure.cmd
cmake --build src\obs-studio\build_x64 --config RelWithDebInfo
```

Launch the desktop frontend from the generated runtime directory so it can find its plugins and data.

```cmd
cd src\obs-studio\build_x64\rundir\RelWithDebInfo\bin\64bit
obs64.exe
```

## Use a scene template catalog

To use packages from a catalog, obtain each archive's SHA-256 from the publisher's authenticated release manifest or directly from the publisher through a trusted channel. For an archive you publish yourself, run `Get-FileHash -Algorithm SHA256 .\template.zip` in PowerShell before uploading it.

Create `plugin_config/prism-scene-template/package-sha256.json` relative to the active PRISM configuration directory. In a portable Windows runtime, that directory is `config/PRISMLiveStudio`. Add a separate entry for each package you want to use, including thumbnail and preview packages. The keys are exact, fully encoded HTTPS URLs. Replace the sample URLs and digests below with the publisher's values.

```json
{
  "https://example.org/templates/scenes.zip": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
  "https://example.org/templates/thumbnails.zip": "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"
}
```

Restart PRISM after editing the file, then open **Scene Template** in the sidebar. PRISM checks the downloaded bytes before unpacking each package. You can browse catalog entries without configuring any digests. On Windows installations with overlay import enabled, choose **Tools → Import Scene Template (.overlay)** to open your own local file without configuring a catalog.

## Optional channel accounts

The default build supports local recording and custom RTMP streaming. To enable a PRISM channel account, register your own OAuth application with the provider. Fill in that provider's credentials and endpoints in [pls-net-url.inl](src/prism-live-studio/libs/libprism/pls-net-url.inl), then rebuild. Keep client secrets in your private build.

Each provider has its own section in the file. Use the provider's API and OAuth endpoints, including any required API version. Keep the numbered placeholders in URL templates for the values identified in the comments. Optional chat, dashboard and sharing actions use the corresponding page URLs.

The table lists the required settings in addition to each platform's client ID and secret. Use HTTPS for the platform endpoints.

| Provider | Required settings | OAuth callback registration |
| --- | --- | --- |
| Twitch | Authorization URL, token URL, token validation URL, Helix API base (including `/helix`), and the full users endpoint | Register the HTTP loopback callback at `127.0.0.1:18637/oauth/callback`. |
| YouTube | Authorization URL, OAuth scope, token URL, and versioned Data API base | Use a desktop OAuth client with a loopback redirect. |
| Facebook | Authorization URL, token URL, and versioned Graph API base with a trailing slash | Register the HTTP loopback callback at `127.0.0.1:18637/oauth/callback` if supported by your app registration. |
| BAND | Authorization URL, code exchange and refresh templates, profile endpoint, and category endpoint | Register the loopback domain. The client uses port 18637 and a per-request callback path. |
| KICK | Authorization URL, token URL, API route template, and `CHANNEL_KICK_REDIRECTURL` | Set the redirect URL to the registered HTTP loopback callback. |

The YouTube thumbnail upload origin and Twitch ingest lookup endpoint are optional. With the Twitch lookup endpoint empty, stream preparation uses the OBS service preset.

A BAND account can list its profile and joined groups. For streaming, obtain the server URL and key from BAND and enter them in **Settings → Stream → Custom**.

## Source and distribution

PRISM Live Studio is licensed under the GNU General Public License version 2. See [COPYING](COPYING).

Some bundled third-party plugins have been modified for PRISM Live Studio (last modified: 2026-12-17).

The application overlay, libraries and plugins are under `src/prism-live-studio/`. Changes to pinned OBS sources are distributed as patches in `src/prism-live-studio/patches/`.

OBS Studio and bundled third-party components retain their respective license notices. See [COPYING](COPYING), the [third-party notice index](LICENSES), [COPYING at the pinned OBS Studio revision](https://github.com/obsproject/obs-studio/blob/72e86655715d9a25d69ce446aa4dd44ba58e10d2/COPYING) and the licenses accompanying individual components, including the [Spout plugin](src/prism-live-studio/plugins/sources/win-spout2/LICENSE) and the [Spout2 SDK](src/prism-live-studio/plugins/sources/win-spout2/data/LICENSE-Spout2.txt).
