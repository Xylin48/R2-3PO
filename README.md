# R2-3PO

R2-3PO is a C program with separate core, shell, diary, life-log, visual, eye, and hearing modules.

**Treat first launch with R2’s live data as the final deployment step.** Use disposable fixtures, standalone model and device checks, and the [rollout-readiness checklist](docs/rollout-readiness.md) before installation. The desktop launcher starts with no arguments. The protected overnight installer requires `--activate-reviewed`.

For unattended overnight operation, boot-time activation, crash recovery, and sleep-inhibitor behavior, see [the overnight service guide](docs/overnight-service.md). For the staged preflight, database snapshot, real-device acceptance, and rollback gate, see the [rollout-readiness checklist](docs/rollout-readiness.md). The installer performs a database snapshot/integrity preflight before enabling the service. Do not run the systemd service and the interactive launcher at the same time.

`R2_Launch_Code.sh` checks for an existing R2 process, applies a temporary UID-scoped firewall policy that allows Linux user `r2` to access only local Ollama at `127.0.0.1:11434`, then runs the read-only hardware preflight before compiling, opening the Observer, or launching R2. The firewall does not disable Wi-Fi or affect the desktop account, and is removed when the launcher exits. R2-side preflight, Ollama generation, compilation, workspace writes, Observer, and the core run as `r2`; their Linux `HOME` is `/home/r2` for per-user configuration, while R2's project and data use `/home/x/R2_Home`. Review every `[FAIL]` and resolve it before continuing; `[WARN]` items identify optional or host-specific features that still need checking. You can also run `bash /home/x/R2_Home/R2/tools/preflight_r2_hardware.sh` manually before deployment. The launcher compiles with warnings treated as errors (`-Werror`), matching CI. See the guide for activation and live-device verification.

## Build on Ubuntu/Debian

Install the compiler and development libraries:

```sh
sudo apt-get update
sudo apt-get install -y build-essential libcurl4-openssl-dev libsqlite3-dev libjson-c-dev libpulse-dev libfaketime ffmpeg vlc python3-vlc xdotool pulseaudio-utils python3-tk mpg123
```

Compile the complete C application from the repository root. The default Makefile, interactive launcher, and CI all use the same strict flags (`-Wall -Wextra -Werror -O2`), so compiler warnings stop the build:

```sh
make clean all
```

The resulting executable is `./r2`. To remove it, run `make clean`.

## Ollama model: conversation and vision

R2 uses `llama3.1:8b` for conversation and `qwen3-vl:4b-instruct-q4_K_M` for camera/TV visual perception. Both use the existing local Ollama endpoint and share R2's memory; the visual model supplies evidence rather than a second conversational identity.
Foreground and helper calls use the current explicit non-thinking sampler (`temperature=0.7`, `top_p=0.8`, `top_k=20`, `min_p=0`, `presence_penalty=1.5`, `repeat_penalty=1.0`). The generation budget is available for the answer. The conversation reads the final `message.content` field.
Install both models locally before launching R2 (no automatic downloads):

```sh
ollama pull llama3.1:8b
ollama pull qwen3-vl:4b-instruct-q4_K_M
ollama run llama3.1:8b
```

At the Ollama prompt, test a short message and then enter `/bye`. The launcher
reports both required model names. Llama 3.1 handles text, while Qwen3-VL
interprets images from the camera and chosen display as separate, source-labeled
observations. Raw images are never sent to the text-only Llama model. Neither
model takes raw microphone PCM through this chat API; Ears still uses a separate
local Whisper speech-to-text path. Inference shares the existing Ollama request
lock; conversation-owned visual observations queue ahead of opportunistic
background work. Watch continues raw capture without automatically producing
descriptions. The Visual library records completed explicit analyses separately.

R2 builds a completed conversational response from the current user message and
relevant memories/perceptions. A separate intent-summary inference is not used as an
intermediate replacement for the answer. Build and smoke tests do not replace a live
test with the locally installed Ollama model and actual Eyes/TV setup.

## Compilation source inventory

The Makefile lists all 20 C translation units and their headers. The core and shell own startup, shutdown and interaction. The two holiday modules supply presentation while the shell retains theme selection. The Diary, Life Log, Sensory Journal, Reality, Reward, Addiction, Alternate-Self and Imagination modules own their respective state. Eyes and Visual handle frames and interpretation. Ears uses Audio Discovery, Audio Capture and Audio File for independent PCM sources. R2Sounds and R2Reply handle local sound effects and reply cleanup.

In an interactive session, the display-only `V-Webcam.py` window mirrors the existing Eyes frame stream. Visual inference can publish a normalized focus region for the overlay. The viewer uses the already captured frames.

GitHub Actions checks shell-script syntax and compiles this source set on pushes to the audit branch and the configured main branches. It also runs isolated smoke tests for file-authoritative money (seed, deletion, restart, deposit/withdrawal, purchase rollback, and cents) and the GBA launcher/lifecycle. These tests do not exercise Ollama, live audio/video devices, or the user's actual graphical desktop.


## Choice Lab, age, senses, and money

The Choice Lab is open-ended, not an enumerated menu: R2 can consider any proposed choice using current needs, memories, self-facts, and learned preferences. The existing Alternate-Self Lab persists hypothetical branches separately from factual events. R2 can use the shell commands `alternate list`, `alternate show <id>`, `alternate create name|scenario|assumptions|predicted outcome|conclusion|optional evidence event ID`, `alternate compare <id> <id>`, `alternate retain <id>`, and `alternate discard <id>`. The model can list/show/compare branches through `[ALTERNATE_LIST]`, `[ALTERNATE_SHOW] id`, and `[ALTERNATE_COMPARE] id id`, and save open-ended alternatives through `[ALTERNATE_CREATE] name|scenario|assumptions|predicted outcome|conclusion|optional evidence event ID [END ALTERNATE_CREATE]`. There is no hardcoded menu of choices. Stored branches remain hypothetical and are separate from factual memories; explicitly stated hypotheticals extracted from responses are imported into the lab without duplicating their Life Log event.

Sensory counterfactuals can ask what a hypothetical view, sound, taste, smell, or touch might reveal without activating Eyes/Ears or changing the world. R2 receives recent Life Log evidence alongside current needs, memories, self-facts, learned food/ingredient preferences, and taste metrics. He must label imagined details as predictions, distinguish observations from guesses, and never update preferences as though an imagined sensation actually occurred. Only real experiences or explicit feedback update learned preferences. Food enjoyment is mapped from R2's accumulated average -2..+2 food ratings into the shared 0..100 habit score; unrated food starts neutral, and satiety/fullness remains a separate need value.

R2's age is measured from the filesystem birth/creation time of `R2/r2_original_conversation.txt` (the original conversation archive), saved in Reality metadata so later edits do not reset it. If the file is absent or the filesystem does not expose a creation timestamp, age is left unestablished rather than guessed from modification time.

Original conversation archives over 256 KiB stay on disk so startup and live dialogue have room to run. During conversation, R2 searches the original read-only and supplies up to four complete matching lines as historical evidence, with their byte offsets. When the selected evidence exceeds the model's context window, R2 reviews it in fragments and keeps the complete selected evidence in a linked Life Log snapshot.

Money is a crude persistent prototype, not a built-in shop. `money` shows carried cash and piggybank balance; `money receive 40` records an explicit gift/payment as cash; the initial $5 is seeded once into the physical `Pockets/Wallet/` directory as five separate `$1` files (`money`, `money(1)`, etc.). Deleting a bill deletes that dollar permanently, including across restarts. `change.txt` records cents below $1; the piggybank `room/piggybank/account.txt` and SQLite account are derived summaries, not the source of truth. `money deposit 1.50` moves physical value from `Pockets/Wallet/` to `room/piggybank/`; `money withdraw 0.50` returns it. `money buy Soda | 3.50 | A drink | fridge` deducts carried cash first and then piggybank funds, and adds the item to fridge stock; if item placement fails, funds are restored. Purchases are rejected when funds are insufficient. Each money operation is bounded to $1,000,000. No store stock, products, or prices are hardcoded.

## Diary, Life Log, and persistent-memory continuity

The private diary remains in `diary_entries` in `R2/r2_memory.db`, with dated Markdown mirrors in `R2_Diary/`. Diary prose is not copied into the Observer Log. Each diary entry is cross-referenced in `r2_diary_entry_links` to a private-category Life Log event; the Life Log event contributes a concise pointer to the existing searchable-memory system, while the original diary text stays in its authoritative diary row and Markdown mirror. Failed secondary writes remain pending and can be retried. The persistent scheduler periodically publishes accepted conversation archives, reflection completions and Markdown mirrors independently of the optional autonomous-reflection worker. This is storage maintenance, not a second reply request.

At startup, R2 reconciles existing diary rows with the Life Log in bounded batches of 100. The per-entry link is idempotent, so restarting does not intentionally duplicate already-linked events. Autonomous reflection receives three distinct inputs: recent diary entries, relevant recent Life Log events, and memories retrieved through the existing memory interface. These sources remain separate evidence types; diary interpretations are not automatically treated as verified facts. The Observer's explicit public-event allowlist continues to exclude private diary entries and thinking events.

## Persistent reality, room, and inventory

The Reality engine stores self-continuity, world-continuity, current objects,
collection-memory events, food experiences, and learned preferences in its own
`r2_reality.db` at `/home/x/R2_Home/R2/r2_reality.db`. The existing
`r2_memory.db` remains the core searchable-memory and Life Log database. On
first startup, a one-time migration copies older Reality state from
`r2_memory.db` into the dedicated database without replacing the Log or diary.
World changes are recorded in the Life Log and indexed in persistent memory;
major object changes also create a short factual diary note. The engine supplies
the current authoritative state to each conversation turn.

On startup, R2 creates these workspace directories if missing:

- `room/` — objects currently in the room
- `room/shelf/` — physical shelf location
- `room/box/` — physical storage-box location
- `Pockets/` — portable inventory; item mirrors and the physical wallet share this hierarchy
- `Pockets/Wallet/` — physical wallet; each bill is a separate file and `change.txt` stores cents
- `fridge/` — fixed home fridge, with human-readable mirrors for the separate fridge inventory
- `room/piggybank/` — authoritative bank money files and derived `account.txt` summary; SQLite is also a derived balance summary

The dedicated reality database stores current objects, needs, collection-memory events, food experiences, and learned preferences. The separate `r2_addictions.db` stores enjoyment updates and voluntary-choice history for foods and other activities. A high enjoyment score alone never creates an addiction label: the evaluator requires repeated choices across multiple days, and logs meaningful enjoyment/status changes to the Life Log. The shell commands `addictions`, `give <item> <quantity>`, `give money <quantity>`, and `gameboy verify` expose the habit history, creator gifts, and console verification. Creator gifts are recorded in the Life Log; ordinary gifts create tracked objects from nothing. `give money 5` creates five individual inventory items with unspecified denominations. Use `money receive 5` to record a $5 cash gift in the wallet. The desktop Observer Log explicitly allowlists factual `creator_gift`, `enjoyment_changed`, and `addiction_status_changed` events; private thoughts and diary content remain excluded. The addiction database references target names and event evidence while ordinary searchable memory receives concise Life Log pointers through the existing integration. The fridge has its own independent `r2_fridge.db`; its stock is not stored in the room inventory database. If the fridge is completely empty, it stays empty; R2 must explicitly add or store food before he can eat it. R2 can inspect it with `fridge`, move one item into his pockets with `fridge take burger`, eat directly from it with `fridge eat burger`, or store a tracked inventory item with `fridge store burger`. World actions that add an item to or move an item into the `fridge` container write to the fridge database rather than the room-object database. The fridge is physically at home and is accessible only while R2 is home. The persistent location state is synchronized with the Reality database: while away, R2 can access only his portable `Pockets/` inventory and `Pockets/Wallet/`; room objects and fridge stock are inaccessible until he returns home. The physical folders `Pockets/` and `Pockets/Wallet/` mirror portable items and hold authoritative money files; legacy `.r2item` mirrors from lowercase `pockets/`, `pockets/wallet/`, `room/pockets/`, and `room/wallet/` are migrated non-destructively on startup. If an object is in R2's pockets, its `.r2item` file is placed in `Pockets/`; moving it elsewhere updates its mirror location. Current inventory stays exact even when the collection-memory record loses precision. On startup, R2 creates `room/food_metrics.xml` if it is missing. Put one XML entry per line inside the `<foods>` root, for example `<food name="burger" fullness="100" energy="10" ingredients="bread,beef,cheese" taste="savory, warm, salty" />`. `fullness` is the modeled fullness/hunger-meter increase from eating (0–100); the meter drains toward zero over roughly three modeled hours without food; `energy` is an optional energy bonus; `ingredients` is a comma-separated ingredient list; `taste` is an optional sensory description. These fields describe food, not a hard-coded like/dislike. If `eat <food>` has no explicit value, R2 looks up the food by name in this file and reports an error rather than guessing when no metric exists. Legacy fridge rows that predate per-item nutrition columns keep their names and quantities, but migrate with unknown fullness/energy set to `0/0`; they remain in inventory but cannot be eaten as a meal until valid nutrition is explicitly configured. A caller-supplied guess cannot override unknown or non-nutritive stored metrics.

Shell examples:

```text
room
room add Toy | Small plastic toy | shelf | 1
room move Toy | pockets
pockets
pockets wallet Toy
wallet
fridge
fridge take burger
fridge eat burger
room move Toy | box
world status
```

R2 can use the `[WORLD]` tool marker to inspect the room, record or move
objects, update hunger by eating, advance sleep recovery, and save reported
dreams and explicitly evidenced self-state facts. Food fullness values are
modeled inputs rather than biological measurements. These operations return a
result to the model; R2 must not claim success when a write fails.

Need model: the 0–100 hunger/fullness meter decreases toward zero over roughly
three modeled hours without food; eating raises it by the configured fullness
points, capped at 100. Sleepiness increases with modeled time and energy falls;
sleep advances time before reducing sleepiness and restoring energy. The shell
accepts `eat <food>` (uses XML metrics), `eat <food> | <fullness 0-100>`, and
`sleep <hours>`. Satisfaction is tracked separately on a 0–150 scale. After a successful meal, the local model records a subjective
satisfaction estimate from -2 (dislike) to +2 (enjoyment) using the configured
ingredients, sensory description, and R2's prior ratings. Fullness and satisfaction
are independent: a filling meal can be disliked, and a tasty snack can be unfulfilling.
Ingredient and food preferences are averages learned from rated experiences, not
hard-coded likes/dislikes. When evidence is weak, the model is instructed to record
neutral satisfaction and acknowledge uncertainty. The XML may include `ingredients`
(comma-separated) and `taste` attributes as well as `fullness` and optional `energy`.

Collection memories preserve exact quantities for 7 days, become approximate
(rounded to a nearby group of five) for days 7–30, then become vague recollections
without exact quantity or timing. This decay applies only to collection memory:
current inventory quantities and object locations remain exact. For example, R2
can forget how many rocks he collected while still knowing he currently has 20 rocks
in `Pockets/`. Dream entries remain simulated reports, not waking events or
independently verified facts.


## Desktop observer and future activity sessions

The launcher opens a small read-only **R2-3PO — Observer Log** window before R2 starts. It polls the Life Log and shows only an explicit allowlist of factual world events (for example, adding or moving an object, taking food, or a purchase). It does not display conversation transcripts, thoughts, diary entries, beliefs, or private notifications. The observer runs as Linux user `r2` so the private database does not need wider read permissions; the observer itself opens SQLite in read-only/query-only mode. Approved public events are appended chronologically to `/home/x/R2_Home/R2_Log/Activity.txt` (configurable with `R2_ACTIVITY_FILE`). The file contains only factual summaries—not thoughts, diary entries, or private notifications. The observer reconciles missed permitted events from its read-only Life Log in bounded batches after restart, using complete event-ID records to avoid duplicating older Activity.txt lines. Enrolled Life Log records carry their native generation as well as their numeric ID. Existing numeric-only lines are retained; the first enrolled replay records a compatibility baseline and matches those legacy lines only by exact public bytes, without claiming their historical generation. A distinct enrolled generation does not deduplicate against that baseline or another generation. Conflicting bytes for an already recorded scoped identity, an unavailable generation for an enrolled archive, or an incomplete generation token require review; the live window remains independent of archive write failures. The observer never overwrites existing history and repairs a torn tail only when the original record's identity and bytes can be matched. A divergent same-generation restore still requires explicit reconciliation. Install `python3-tk` if the desktop Python installation does not include Tkinter.

The C Life Log now has generic persistent activity-session APIs, also callable through R2's `[WORLD]` actions: `[WORLD] activity_start|activity key|activity or game name|optional details` and `[WORLD] activity_end|activity key|last verified state|stop reason|optional details`. A session records its start, end, duration when measurable, last verified state, and stop reason; missing knowledge should be recorded as `unknown`, never invented. Keys are generic (for example, a future game integration could use `gameboy:game-title`), not tied to a hardcoded device. The observer accepts `activity_started`, `activity_progress`, `activity_ended`, `departure`, `arrival`, and `location_changed` event types. The observer does not invent sessions or assume that R2 owns a device: **no Game Boy is created or logged until it is actually added and its play integration exists**. Location transitions are executed through the explicit `[WORLD] location|name|home-or-outside` action, not inferred from conversation text. The transition state persists across restarts; only an away-to-home transition generates the private `Welcome Home` memory update. The initial home baseline does not trigger it.

 
## Virtual Game Boy Advance console

The GameBoyAdvance.py program is the source for R2's virtual console. Run bash install_gameboy_console.sh from this repository to install the executable at /home/x/R2_Home/Devices/GameBoyAdvance/GameBoyAdvance (override the destination with R2_GAMEBOY_DIR). The emulator stays external at /usr/games/mgba-qt by default; set R2_MGBA_EXECUTABLE if the path differs. The installer also registers a desktop-app entry at `/home/x/.local/share/applications/GameBoyAdvance.desktop` (override with `R2_DESKTOP_DIR`); launch it from the application menu rather than running the `.desktop` file through bash. The desktop launcher and `gameboy` shell command power on using the one ROM recorded in the cartridge slot; `gameboy verify` checks the emulator executable, writable directories, and current ROM path before launch. The console creates its own gameboy.db, Cartridges/, Saves/, and State/ directory. Loose .gba, .gb, and .gbc ROM files belong in Cartridges/. The gameboy.db file contains only the single cartridge-slot record (the current ROM path/title, or NULL when empty); power state, process/session details, and device event history live separately in State/console_state.db. The ROM files themselves are never replaced or deleted by cartridge changes.

Opening the executable with no arguments is equivalent to powering the console on. Powering on with no cartridge leaves the console on but does not start mGBA. Cartridge insertion/ejection is rejected while powered on. Power off stops the emulator without issuing an in-game save command or creating a save state; the cartridge remains inserted until explicitly ejected while powered off. Ordinary game save data is stored separately in Saves/. The console uses its own mGBA configuration, disables periodic save-state autosaving, rewind, and the usual save/load-state keyboard shortcuts. mGBA's menu still exists, so this is a console-interface restriction rather than a security boundary against a human manually clicking emulator menus.

R2 can operate the device through verified [WORLD] actions:
- [WORLD] gameboy_status
- [WORLD] gameboy_list
- [WORLD] gameboy_insert|ROM_FILENAME
- [WORLD] gameboy_eject
- [WORLD] gameboy_power_on
- [WORLD] gameboy_power_off
- [WORLD] gameboy_press|BUTTON|DURATION_MS (buttons: A, B, L, R, START, SELECT, UP, DOWN, LEFT, RIGHT)

Controller injection uses xdotool; install it (sudo apt install xdotool) to enable software button presses. The emulator window must be visible in the same desktop session. The Life Log records separate physical console-operation and virtual game-session activities, linked by the console's game title in event details. The console itself records inputs sent, but inputs are not misreported as in-game achievements. Coin pickups, flagpoles, item collections, level completion, and similar events require a separately verified game-specific adapter and are not implemented by this initial device layer. No game is assumed to be installed or owned; the cartridge library begins empty.

 
Verified-game-event adapter contract: future game-specific adapters may call the private Python API record_verified_game_event() only after independently detecting a state change. The API requires an active emulator session, an allowlisted event type, and an evidence source prefixed with adapter:. These events are stored as virtual-context events in State/console_state.db, then the R2 bridge copies them into the authoritative Life Log and acknowledges them after the Life Log record and idempotent reward both succeed. Observer/Activity.txt displays the resulting public game-event summaries. The current build provides this event pipeline but does not yet ship a Mario, Zelda, Metroid, or other game-specific detector; it never infers a pickup or victory from controller input alone.


## Virtual Game Boy Advance and physical cartridge handling

The virtual console is installed under `/home/x/R2_Home/Devices/GameBoyAdvance/`; R2's device root is `/home/x/R2_Home/Devices/`. Its `gameboy.db` stores only the single cartridge slot (one inserted game or empty). Runtime state, events, and the separate cartridge-location inventory are stored under `State/`.

Each supported ROM file in `Cartridges/` represents one loose physical cartridge. Exact Linux filenames identify separate cartridges, including names differing only in case; move commands accept a case-insensitive spelling only when it uniquely identifies a known cartridge. When first discovered, it is registered as an item carried in R2's pockets. `gameboy_list` reports each cartridge's current location. Use `gameboy_move_cartridge|FILENAME|shelf`, `...|box`, `...|room`, or `...|pockets` to move a loose cartridge; only a cartridge in pockets can be inserted. R2 must retrieve a cartridge from the shelf or box before inserting it. Insertion transfers it to the one cartridge slot; ejecting transfers it back to pockets. Cartridge locations persist separately from the one-slot database. ROM files remain in the device's `Cartridges/` directory as the software payload; their tracked location determines whether R2 can physically access them.


## Learning rewards and temporary enjoyment feedback

The reinforcement engine uses a dedicated `r2_rewards.db` ledger under `R2/`; it does not replace the Reality, Life Log, memory, diary, or Addiction databases. Successful food consumption earns a small positive signal, successful workspace file generation earns positive feedback, and a failed write receives a small corrective signal. Only adapter-verified Game Boy state changes are eligible; raw controller presses and guessed achievements are not. Verified game events use generic event categories rather than assumptions about a specific game.

Positive signals are capped at +1 through +5 points. Corrective signals are capped at -7 points, and the temporary enjoyment modifier decays over 30 minutes. This modifier is separate from persistent food preferences, so a mistake does not permanently teach R2 to dislike an activity. Each reward row stores its linked Life Log event ID and memory-indexing status; startup retries interrupted links without duplicating an already-created event. Reinforcement summaries are bridged to the Life Log, searchable memory pointers, and Observer's existing public enjoyment-change allowlist; private diary prose is never copied into reward-event details. Rewarded voluntary activities may also inform the existing Addiction/habit evaluator through its public API.

Each successfully persisted diary entry receives the normal +1 feedback signal. Diary rewards do not hard-code a person's name or a particular identity correction; corrections should be learned from general experience and validation rather than a name-specific phrase rule. Reward points are simulated feedback, not a measure of R2's worth or consciousness.


Money is backed by individual files in `Pockets/Wallet` and `room/piggybank`: each `money`/`money(N)` file represents $1, `change.txt` represents cents, and SQLite/account text are derived summaries. The five-dollar wallet grant occurs once only; deleting or spending a money file does not cause it to be recreated.


## Game Boy Advance console

The console controller is installed at `/home/x/R2_Home/Devices/GameBoyAdvance/GameBoyAdvance`. The installer places a desktop-entry copy at `/home/x/R2_Home/Pockets/GameBoyAdvance.desktop` and registers a normal desktop launcher under `~/.local/share/applications/`. The pocket file is launcher metadata, not a shell script; launch it through a desktop-entry handler rather than executing it as a command. The configured emulator defaults to `/usr/games/mgba-qt`; override it with `R2_MGBA_EXECUTABLE` if the executable is elsewhere. The installer checks the controller and launcher paths and reports whether the emulator path is executable. After installing mGBA, run the controller's `verify` command to inspect emulator and cartridge-slot state. An empty cartridge slot is valid when R2 does not yet own a game; do not record game ownership or play activity until a cartridge and actual session are verified.

## CRT television and built-in VCR

The CRT television is seeded as a persistent physical object in R2's Reality world at `room`; initialization uses `INSERT OR IGNORE`, so an existing TV object that R2 has moved is not moved back on restart. TV power, selected input, explicitly connected external devices, inserted VCR tape, transport state, and per-file playback position live in the authoritative `r2_reality.db`. The GUI reads Reality state read-only and sends controls to the running shell through the private Unix socket `/home/x/R2_Home/R2/tv-control.sock`; it does not write SQLite state itself. The room launcher runs the GUI as Linux user `r2`, which owns the private database and socket. It removes the desktop user's `XAUTHORITY` and passes `DISPLAY`; launch the TV while `R2_Launch_Code.sh` is running, because that launcher temporarily grants `r2` access to the desktop display. The launcher keeps a terminal available for `sudo` authentication if needed.

Run `bash install_tv.sh` from this repository to place the device files under `/home/x/R2_Home/room/TV/` and create the media directory `/home/x/R2_Home/VCR_Tapes/`. Open `room/TV/TV.desktop` from R2's room to launch the GUI. The installed `device.txt` is descriptive metadata; Reality remains authoritative. Set `R2_HOME`, `R2_TV_DIR`, `R2_VCR_MEDIA_DIR`, `R2_REALITY_DB`, or `R2_TV_SOCKET` to override default paths when running/installing in a test environment. The shell must be running for GUI controls to change Reality state.

The built-in VCR is AV input 1. Place supported video files in `VCR_Tapes/`, then use the GUI's insert/play/pause/stop/eject controls. Tape position is saved in Reality and retained when a tape is ejected and reinserted. Playback depends on the local VLC/libVLC runtime. When the VLC player actually starts, pauses, stops, ends, or errors, the GUI sends a bounded event through the local R2 socket into the Life Log; these are renderer-state records, not proof of what a person watched. AV inputs 2–4 and RF channels 2–13 remain `NO SIGNAL` unless a named device has been explicitly connected to that input/channel. Unused RF channels stay unavailable; no static or snow-show is fabricated. TV power and source selection do not imply that R2 is watching and do not open Eyes or alter visual attention.

The automated tests cover read-only state display, control-command validation/socket transport, empty versus connected signal sources, persistent VCR position display, and installing the device files under a temporary `room/TV/` directory. They do not prove that VLC opens on the real desktop; verify that interactively on R2's machine.

## Ollama CPU/GPU placement

R2 does not force Ollama to use CPU-only inference. Ollama normally detects supported GPU hardware and chooses an available placement; `ollama ps` reports the active processor split. If it reports `100% CPU`, Ollama is not currently offloading model layers to a GPU. That is usually a host-side GPU discovery, driver/backend, permissions, or unsupported-hardware issue; a C request option cannot make an unsupported GPU usable.

On this R2 host, the interactive launcher detects the GeForce GTX 1050 Ti and defaults to `R2_OLLAMA_NUM_GPU=20`, requesting partial layer offload to fit the card's 4 GiB VRAM more conservatively than forcing every layer onto it. The overnight service uses the same 20-layer request. Set `R2_OLLAMA_NUM_GPU=0` to return to Ollama's automatic placement, `-1` to request all layers, or another positive number to request a different layer count. A request is not proof of acceleration: the startup preflight now sends the same layer policy, keeps the model warm, queries Ollama's `/api/ps` VRAM allocation, and reports the visible NVIDIA device. If the report shows no VRAM use, inspect the Ollama service logs and `nvidia-smi`; the request option cannot compensate for an unsupported or undiscovered backend.

Before final activation, use the standalone model preflight in the [rollout-readiness checklist](docs/rollout-readiness.md). For the desktop Ollama endpoint, `ollama ps` reports the processor split after the probe loads the model.

For NVIDIA, check `nvidia-smi` and the Ollama service log; for AMD, check the installed ROCm/Vulkan backend and device permissions. See the [Ollama GPU guide](https://docs.ollama.com/gpu) and [troubleshooting guide](https://docs.ollama.com/troubleshooting). A successful configuration should show a CPU/GPU split in `ollama ps` rather than `100% CPU`.

## Conversation work scheduling and RAM reuse

R2 keeps a bounded, short-lived RAM cache of persistent-memory retrieval results (12 entries, 12-second monotonic TTL, 32 KiB maximum per value). Persistent-memory writes invalidate the cache. Related Life Log history is searched fresh for each conversation turn; current Reality and live visual observations are also assembled separately rather than reused as stale cached state. This lets the program reuse recent database retrieval work without treating RAM as a processor or allowing old state to masquerade as live reality.

Ollama requests are serialized. Foreground conversations take priority over opportunistic vision and background model calls; an in-flight background request checks the foreground wait queue and yields when possible. The C application, SQLite, prompt construction, scheduling, and cache still use the CPU. System RAM holds the model/runtime working set and cached context; it cannot execute model layers itself. A supported GPU backend is required for actual GPU inference.

R2 sends the exact user text with its input source and first-person identity in the answer request. Completed actions supply their recorded result as a tool message for the first follow-up. An unanswered turn remains recorded, and a completed action's recorded result can still be displayed.

Foreground conversation requests allow up to six hours per request by default. Set `R2_OLLAMA_TIMEOUT_SECONDS` before launching R2 to choose a timeout from 30 seconds up to 6 hours; for example, `export R2_OLLAMA_TIMEOUT_SECONDS=2700` sets a 45-minute limit. Invalid values fall back to the six-hour default. This changes the wait limit, not model speed, and shutdown can still interrupt an in-flight request.

## Overnight service (start at boot and recover from crashes)

For an unattended session, install the systemd service from the repository at its established location, `/home/x/R2_Home/R2`. This is separate from the interactive desktop launcher: service mode has no terminal prompt or Observer popup, but keeps the initialized R2 core, autonomous-thinking/diary workers, and local TV-control server alive until systemd stops it.

Before installing, make sure the local Ollama installation has the required model. This project intentionally does not download models or update package indexes during service startup:

```sh
ollama pull llama3.1:8b
ollama pull qwen3-vl:4b-instruct-q4_K_M
```

Complete the [rollout-readiness checklist](docs/rollout-readiness.md) before installing R2 or launching him with his live data. For the final activation, verify and install the root-owned bootstrap using the [overnight service guide](docs/overnight-service.md), then run it from its installed location:

```sh
sudo /usr/local/sbin/r2-3po-install --activate-reviewed
```

The installer refuses to rebuild while an R2 process is already running, prepares missing data-only folders as the `r2` account, then creates a private, consistent snapshot of all five SQLite databases and requires their integrity audit to pass before activation. It also checks existing database-file permissions. Only then does it compile the current source to a process-specific temporary executable, preserve the previous binary, install `r2-3po.service`, and request immediate startup. If activation or core initialization fails, it attempts to stop and disable the service, and restores the previous executable when available. Recovery requires a separate decision to start R2.

Useful operations:

```sh
sudo systemctl status r2-3po.service
journalctl -u r2-3po.service -f
sudo systemctl stop r2-3po.service
sudo systemctl start r2-3po.service
sudo systemctl disable r2-3po.service
```

The supervisor restarts unexpected exits during normal service. The service runner checks the local Ollama API and completes real text and image probes with `llama3.1:8b` and `qwen3-vl:4b-instruct-q4_K_M` before starting the core. The rollout checklist describes the GPU and context retries. The installer waits for the core readiness marker before enabling the service at boot. If activation fails, it stops and disables the service before restoring an available previous executable, which stays stopped. The runner uses the existing `libfaketime` installation with a fixed `-852076800`-second timestamp offset, so R2's private clock rolls naturally through 1999 into 2000 and beyond and does not reset on relaunch; it does not alter Linux's actual clock, run `apt-get update`, or pull models automatically. A sleep inhibitor requests that the host not suspend during the session; firmware, power loss, forced shutdown, and administrative overrides can still stop it.

Sound assets remain host-local at `/home/x/R2_Home/R2_sounds/FX`. Check the speaker, camera, microphone, and VLC dependencies with standalone tools in the desktop session before final activation. Use `R2_Launch_Code.sh` for the interactive desktop shell and Observer window after signoff.

**Activation boundary:** installing this service on GitHub does not activate it on the physical Linux host. Run the installer on that host, then check `systemctl status` and `journalctl` before relying on an overnight run.


### Evidence-linked learning and unfinished intentions

Existing Life Log activity start/end records form the first episode source. Use a completed activity with an actual recorded checkpoint. The optional learning annotation describes an assessment of that occurrence, identified by its end event ID.

- `log episodes notebook|checkpoint alpha` finds matching episodes and shows their original start and end event IDs. Omit the qualifier to see alternatives. `log search notebook` still searches the broader original chronology.
- `log outcome 420|notebook exercise|quiet|success` assesses one completed activity. Other ratings are `neutral` and `failure`. Repeating the same assessment does not count it twice. Assess a new independent activity to add a counterexample.
- `log lesson notebook exercise` compares assessed options in that scope. A unique positive leader is a conditional recommendation based on the recorded sample. A single option, a tie or nonpositive results leave the comparison inconclusive.
- `log pause notebook rewrite|420|meal_eaten` remembers a checkpoint and the exact kind of subsequent event that makes it eligible to reconsider. `log intentions` shows its status and the matching event, if any. `log cancel notebook rewrite` or `log complete notebook rewrite` closes it. A later explicit pause at a new checkpoint can open the key again. Eligibility is advisory and never runs an action by itself.

Choice, recall and resumption questions can include relevant evidence in R2's existing conversation context. All records use additive tables in the existing Life Log database. Previously recorded activities can be annotated when their source events and checkpoint are available.
