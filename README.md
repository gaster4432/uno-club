# UNO Club — native C++ online UNO

A two-player native desktop UNO game with online play and a local CPU opponent. **The game is not a browser game or WebAssembly game.** C++ owns the rules, card state, rendering, controller input, network client, and voice capture/playback. The Cloudflare Worker is a small matchmaking/signaling relay only.

## Stack

- **C++17 game and rules:** based on the reusable card/deck implementation in [Gusabary/UNO](https://github.com/Gusabary/UNO), MIT licensed. Its `Card` matching rules and `Deck` construction are retained; the seeded shuffle was changed to a cross-standard-library Fisher–Yates shuffle so both native peers can reproduce the same deal. The turn engine and raylib UI are this project’s C++ code. The upstream MIT license is kept at `third_party/Gusabary_UNO/LICENSE`.
- **Native rendering and input:** [raylib](https://www.raylib.com/) with HiDPI/MSAA flags and a mipmapped trilinear-filtered 128 px font atlas for crisp text at both large and small sizes, including its native gamepad API. [NanoSVG](https://github.com/memononen/nanosvg) rasterizes the bundled Lucide SVG icons for raylib. Card dealing, plays, draws, selection, wild-picker, toast, and win states are animated locally; animations are visual only and never change the validated game state.
- **Peer communication/signaling client:** [libdatachannel](https://github.com/paullouisageneau/libdatachannel) for WebRTC DataChannels, audio tracks, ICE, and the matchmaking WebSocket.
- **Voice and game audio:** one native miniaudio playback device mixes encrypted WebRTC Opus voice (20 ms frames via libdatachannel/DTLS-SRTP), polyphonic card/UI sound effects, win/lose stings, and a quiet looping lobby/table track. Microphone audio uses Opus voice mode with DTX/FEC plus a gentle native high-pass, noise gate, and limiter. Music pauses while the microphone transport is live so speakers do not bleed music into the opponent's headset feed; effects duck during voice. Game actions use the WebRTC DataChannel.
- **Matchmaking:** a Cloudflare Worker + Durable Object in `worker/`. It pairs queued players, relays WebRTC offer/answer/ICE messages, and optionally requests short-lived Cloudflare TURN credentials. It does not run UNO rules or render the game.
- **Open assets:** Space Grotesk (SIL Open Font License), Lucide microphone icons (ISC), and Kenney CC0 audio (downloaded from kenney.nl and transcoded to mono WAV for reliable miniaudio decoding). Their licenses and source notes are in `assets/` and `third_party/`.

## Build the native C++ game

Requirements: CMake 3.24+, Git, a C/C++17 toolchain (Visual Studio 2022 on Windows or GCC/Clang on Linux), OpenSSL development files, and internet for the first dependency fetch. On Windows, install OpenSSL (for example with vcpkg) and configure CMake with its toolchain file.

```sh
cmake -S . -B build -DUNO_BUILD_CLIENT=ON
cmake --build build --config Release
```

Run the resulting `uno_club` executable. CMake copies the bundled font, icons, audio, and `uno.ini` beside it. The INI defaults to your deployed Worker; edit `uno.ini` to change it, or pass `--worker URL` to override it for one run. The same file has an `[audio]` section (`music_enabled`, `effects_enabled`, `sfx_volume`, `music_volume`, `voice_volume`); `--no-music`, `--no-effects`, `--music-volume`, `--sfx-volume`, and `--voice-volume` override those values for one run.

On Windows, libdatachannel uses OpenSSL; with vcpkg, install it and pass the vcpkg toolchain to CMake:

```powershell
vcpkg install openssl:x64-windows
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=C:/path/to/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_INSTALLED_DIR=C:/path/to/vcpkg/installed -DVCPKG_TARGET_TRIPLET=x64-windows
```

The rules engine can be built and tested separately without fetching the rendering, WebRTC, and audio libraries:

```sh
cmake -S . -B build-rules -DUNO_BUILD_CLIENT=OFF -DBUILD_TESTING=ON
cmake --build build-rules
ctest --test-dir build-rules --output-on-failure
```

## Run matchmaking locally

From `worker/`:

```sh
npm install
npm run dev
```

In Windows PowerShell, use `npm.cmd install` and `npm.cmd run dev` if script execution policy blocks `npm.ps1`.

For a local Worker, override the INI setting for that run:

```sh
./build/uno_club --worker ws://127.0.0.1:8787/match
```

On Windows, run `build\Release\uno_club.exe --worker ws://127.0.0.1:8787/match` (the exact output folder depends on the CMake generator).

Deploy the Worker:

```sh
cd worker
npm install
npx wrangler deploy
```

In Windows PowerShell, use `npm.cmd install` and `npx.cmd wrangler deploy`.

The deployed Worker URL is already the default in `uno.ini`, so run `uno_club` without arguments. To override it temporarily:

```sh
uno_club --worker wss://uno-club-matchmaker.archlinuxkid99.workers.dev/match
```

### TURN for restrictive networks (recommended for public matches)

Without a TURN key the Worker supplies Cloudflare STUN only. Direct WebRTC works on many networks, but symmetric NATs/firewalls may require a TURN relay. To enable Cloudflare TURN:

1. Create a TURN key in Cloudflare **Realtime → TURN Server**.
2. Store its ID and API token as Worker secrets (do not put the API token in source control):

   ```sh
   npx wrangler secret put TURN_KEY_ID
   npx wrangler secret put TURN_KEY_API_TOKEN
   ```

   In Windows PowerShell, use `npx.cmd` for these commands.

3. Redeploy. At match time the Worker requests one-hour ICE credentials and sends them to each native peer. If credential generation fails, it falls back to STUN.

The TURN key token needs permission to generate TURN credentials. See [Cloudflare’s TURN credential guide](https://developers.cloudflare.com/realtime/turn/generate-credentials/).

## Controls

| Action | Keyboard / mouse | Controller |
|---|---|---|
| Move through hand | Left / Right arrows | D-pad or left stick |
| Play selected card | Enter / click card | A (south face button) |
| Play vs CPU (lobby) | Click “Play vs CPU” or Ctrl+C | X (west face button) in lobby |
| House rules screen | Up/Down + Enter/click row to toggle | D-pad Up/Down, A to toggle, B back |
| Draw / pass | Space / click button | B (east face button) |
| Call UNO | U / click button | X (west face button) |
| Mute microphone | M / click mic icon | Y (north face button) |
| Music on/off | N while queued/in a match | Back (middle-left) |
| Leave match / cancel queue | Esc | B while queued; Esc in match |
| Choose wild color | Left / Right, Enter | D-pad, A |

Raylib’s standard gamepad mapping is used. This is intended to work with Xbox and PlayStation-style controllers and the Steam Deck’s built-in controls when running the **native Linux build**. It is controller-ready code, not a packaged or certified Xbox/PlayStation/Nintendo console port; those require each platform’s SDK and publishing process.

## Gameplay and networking notes

- Online play is a two-player, peer-hosted match. Both clients run the C++ rules engine from the host’s match seed and replay validated actions over an ordered WebRTC DataChannel. The Worker never sees the deck or game state. Local CPU games run the same C++ engine on one machine (you are seat 0; `src/cpu_player.cpp` drives seat 1 with paced turns) and need no network connection.
- After choosing CPU or online in the lobby, a house-rules screen lets you toggle: stacking draw cards, Skip/Reverse extra turn (2-player), draw until playable, only-drawn-card-after-draw, force-play drawn card, missed-UNO penalty (draw 2), 7-0 hand swap, Jump-In exact matches, mercy rule (25 cards loses), and first-to-500-points scoring. Defaults can be set in `uno.ini` under `[house_rules]` (plus `cpu_difficulty`). Online, the host's toggles are sent with the match seed and apply to both players. CPU difficulty is selectable for CPU games: Easy blunders often, Normal plays close to optimal with rare mistakes, Hard is relentless.
- The reused card-matching rules allow stacking +2/+4 draw cards by default. Reaction-style house rules that need real-time physical actions (e.g. slap-the-deck variants) are not included.
- Because this is peer-to-peer rather than a trusted authoritative game server, a modified client can cheat; it is intended for casual play, not ranked/tournament play. The Worker queue is currently open; add authentication/rate limits before operating a public service. TURN API tokens stay on the Worker, but short-lived TURN credentials are intentionally handed to matched clients.
- Each player must allow microphone access at the operating-system level. Mute is local. Headphones are recommended because native microphone/speaker audio is not echo-cancelled by this build; music pauses automatically while voice is live, and the small level meter by the mic icon shows local input (white) and opponent voice (green).
- WebRTC media is DTLS-SRTP encrypted. Offer/answer and ICE metadata pass through the Cloudflare Worker; gameplay and voice stay peer-to-peer (or relay through TURN if needed).

## Third-party licenses and assets

- `third_party/Gusabary_UNO/`: MIT, copyright Tao Bocheng; source: [Gusabary/UNO](https://github.com/Gusabary/UNO).
- raylib: zlib license; source: [raysan5/raylib](https://github.com/raysan5/raylib).
- NanoSVG: zlib-style license; source: [memononen/nanosvg](https://github.com/memononen/nanosvg).
- libdatachannel: Mozilla Public License 2.0; source: [paullouisageneau/libdatachannel](https://github.com/paullouisageneau/libdatachannel).
- Opus: BSD-style license; source: [xiph/opus](https://github.com/xiph/opus).
- miniaudio: public domain / MIT alternatives; source: [mackron/miniaudio](https://github.com/mackron/miniaudio).
- Space Grotesk: SIL Open Font License 1.1; source: [Google Fonts](https://github.com/google/fonts/tree/main/ofl/spacegrotesk).
- Mic and mic-off SVGs: Lucide ISC license; source: [lucide-icons/lucide](https://github.com/lucide-icons/lucide).
- Bundled WAV sound effects/music in `assets/audio/`: selected Kenney Casino Audio, Interface Sounds, Music Jingles, and Music Loops files, CC0 1.0; see `assets/audio/KENNEY_LICENSES.txt` and [kenney.nl](https://kenney.nl/assets/category:Audio).
- nlohmann/json: MIT; fetched by CMake.

UNO is a trademark of Mattel. This is an independent fan project and is not affiliated with or endorsed by Mattel.
