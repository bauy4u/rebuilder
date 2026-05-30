---
name: ddnet-server-mod
description: Use this skill when working inside the DDNet repository on server-side modding: gameplay mechanics, entities, DDRace rules, physics-visible behavior, tiles, teams, score/database, console commands, config variables, snapshots, and server/client prediction-sensitive changes.
compatibility: Designed for Codex working inside the DDNet repository.
---

# DDNet Server Mod Skill

Use this skill when the task is about DDNet server-side mod development.

This skill is not a substitute for reading the current checkout. DDNet changes over time, and mod forks often diverge. Always inspect the repository before making claims or edits.

DDNet is a C++ multiplayer game server with authoritative simulation, tick-based gameplay, snapshot networking, shared physics, client-side prediction, map-driven DDRace behavior, console/config systems, and async persistence. Treat every gameplay change as potentially affecting prediction, old clients, demos, maps, score validity, or save/load behavior.

---

## 0. Core Agent Rules

When this skill is active:

1. Do not guess architecture details. Search the current repository.
2. Do not invent paths, functions, classes, commands, config variables, or generator commands.
3. Start from existing nearby code and copy the local style.
4. Prefer small, mod-friendly patches over broad rewrites.
5. Before editing, identify the owner subsystem:
   - server gameplay
   - entity system
   - character/physics
   - DDRace rules
   - tiles/collision/map behavior
   - teams/race/save state
   - score/database
   - console/config
   - snapshots/protocol
   - engine/server networking
6. If a change affects movement, hook, freeze, collision, weapons, tiles, or snapshots, check whether client prediction or rendering also needs attention.
7. After editing, report:
   - subsystem
   - changed files
   - behavior change
   - compatibility risks
   - checks run
   - checks not run

Useful first commands:

```sh
git status --short
find src -maxdepth 3 -type d | sort
rg "<user-facing term or symbol>" src datasrc docs scripts .github CMakeLists.txt
rg "class CGameContext|class CGameWorld|class CEntity|class CCharacter|class CPlayer|class CScore" src
rg "Tick\(|Snap\(|OnMessage\(|OnConsoleInit\(|Register\(" src/game src/engine
```

---

## 1. Server Mental Model

DDNet server logic is authoritative. Clients send inputs. The server simulates the real game state and sends snapshots/messages to clients.

Clients may predict parts of gameplay locally to hide latency. This means a server-only change can still feel wrong if the client predicts a different result.

Use this model:

```text
engine/server
  networking, client slots, map loading, snapshot sending, demos

game/server
  authoritative game context, players, entities, controller, teams, score

game/shared
  physics core, collision helpers, tuning, map items, protocol-visible definitions

game/client
  prediction, rendering, UI, HUD, chat, local components
```

Do not put gameplay rules into engine code unless the behavior is truly engine-level.

---

## 2. First Investigation Checklist

For every modding task:

```sh
rg "<feature name>" src datasrc docs
rg "<similar existing feature>" src/game/server src/game src/engine
rg "<chat command or config name>" src/game/server src/engine/shared
```

Then:

1. Find the closest existing implementation.
2. Trace the flow:
   - input / command / map tile / entity event
   - server tick mutation
   - snapshot/message/broadcast output
   - optional client prediction/rendering
   - optional score/save/database effects
3. Check whether the behavior is:
   - per-client
   - per-player
   - per-character
   - per-team
   - per-entity
   - global server state
4. Check pause/spectator/dead/dummy cases when relevant.
5. Check DDRace team 0, locked teams, solo, super, practice, save/load, and start/finish state when relevant.

---

## 3. Directory Orientation

Verify all paths in the current checkout.

Start with these areas:

```text
src/game/server/
  authoritative game logic

src/game/server/entities/
  physical and gameplay entities

src/game/server/gamemodes/
  game controller / DDRace mode behavior

src/game/
  shared game definitions, collision, physics core, tuning, map items

src/engine/server/
  server engine, networking, clients, snapshots, maps, demos, databases

src/engine/shared/
  console, config, snapshots, network helpers

src/game/client/
  prediction, render components, HUD, UI, client messages

datasrc/
  generated protocol/data source definitions, if present in current checkout
```

Do not assume exact file ownership from memory. Use `rg`.

---

## 4. Main Server Classes to Inspect

When modifying server behavior, locate these classes in the current checkout:

```sh
rg "class CGameContext" src
rg "class CGameWorld" src
rg "class CEntity" src
rg "class CCharacter" src
rg "class CPlayer" src
rg "class CGameTeams" src
rg "class CScore" src
rg "class CScoreWorker" src
rg "class IGameController|class CGameController" src
```

General roles:

| Area | Meaning |
|---|---|
| game context | top-level game server orchestration |
| game world | entity lists, entity tick/snap traversal, entity queries |
| entity | base class for things that tick/snap/exist in world |
| character | physical tee entity and most movement/gameplay state |
| player | client/player session state, owns or references character |
| game controller | game mode and rule-level behavior; `IGameController` has many default implementations and is not a pure abstract interface |
| DDNet/DDRace controller | DDNet/DDRace-specific rule handling, scoring, teams, and tile behavior |
| teams | DDRace team state and team-aware behavior; `CGameTeams` is owned by `IGameController` as `m_Teams` and should be accessed through `Teams()` from controllers |
| score | async persistence and rank/save APIs; `CScore` is owned by `CGameContext` and is usually accessed through `GameServer()->Score()` unless a derived controller provides a convenience method |

For new game modes, also inspect the current game mode template and activation path:

```sh
rg "CGameControllerMod|mod\.h|mod\.cpp|m_SvGametype|sv_gametype|new CGameController" src/game/server src/engine/shared CMakeLists.txt
```

When unsure, inspect constructors, destructors, `Tick`, `Snap`, `Reset`, `OnInit`, and call sites.

---

## 5. Tick-Based Logic

DDNet gameplay is tick-based. Use existing tick helpers and server tick APIs. Do not use wall-clock time for normal gameplay timers unless nearby code already does.

Before adding timers or delayed behavior:

```sh
rg "Server\(\)->Tick|TickSpeed|m_.*Tick|m_.*Time|Tick\(" src/game/server src/game
```

Checklist:

1. Find the current tick order in the checkout.
2. Determine whether your code should run:
   - before entity simulation
   - during entity `Tick`
   - after entity movement/interactions
   - in controller tick
   - in player tick
   - during snap only
3. Prefer existing timing style near the feature.
4. Store tick numbers or tick durations, not floating wall-clock timestamps.
5. Check pause behavior if the feature has timers.

---

## 6. Entity Modding Workflow

Use this when adding or modifying server entities.

Before editing:

```sh
rg "class .* : public CEntity|CEntity\(" src/game/server src/game
rg "InsertEntity|RemoveEntity|m_MarkedForDestroy|Reset\(|Tick\(|Snap\(" src/game/server
```

Rules:

1. Inspect `CEntity` base constructor/destructor in the current checkout.
2. Inspect several concrete entity constructors before copying an insertion pattern.
3. Do not assume base construction automatically registers the entity.
4. Do not assume all entities use the same construction pattern.
5. Do not insert an entity twice.
6. Do not destroy/delete entities directly unless nearby code does so.
7. Follow the existing cleanup pattern for `Reset`, `m_MarkedForDestroy`, owner cleanup, and world removal.
8. If the entity needs client visuals, inspect nearby `Snap` implementations.
9. If it affects collision, damage, hook, movement, or character state, inspect prediction-sensitive code.

Common methods to inspect:

```sh
rg "void .*::Reset\(" src/game/server/entities src/game/server
rg "void .*::Tick\(" src/game/server/entities src/game/server
rg "void .*::TickDeferred\(" src/game/server/entities src/game/server
rg "void .*::TickPaused\(" src/game/server/entities src/game/server
rg "void .*::Snap\(int" src/game/server/entities src/game/server
```

When adding a new entity:

1. Find the closest existing entity.
2. Copy its file layout, constructor style, tick style, snap style, and cleanup style.
3. Decide whether it can use an existing entity type.
4. Only add a new entity type if existing traversal/querying cannot work.
5. Search all uses of entity type enums and fixed-size arrays before changing them.
6. Add spawning through the appropriate map/controller/command path.
7. Build the server.

---

## 7. Character and Physics Workflow

Most gameplay mods touch character state.

Before editing character or movement behavior:

```sh
rg "class CCharacter|CCharacter::" src/game/server src/game
rg "class CCharacterCore|CCharacterCore::|CWorldCore|CTuningParams" src/game
rg "Predict|Prediction|Antiping|m_Predicted|m_Core" src/game/client src/game
```

Decide where the behavior belongs:

| Change type | Likely owner |
|---|---|
| raw movement physics | shared physics core |
| server-only DDRace effect | server character / controller |
| tile-driven status effect | character tile handling / controller tile handling |
| weapon behavior | character or weapon entity |
| hook/collision behavior | shared physics, server character, collision, prediction |
| visual-only effect | client rendering or existing snapshots |
| mod setting | config variable / tuning |

Rules:

1. Do not mutate low-level core fields randomly. Use existing setter/helper patterns when available.
2. If shared physics changes, inspect both server and client users.
3. If server-only movement changes, check whether client prediction needs matching behavior.
4. Check freeze, deep freeze, live freeze, solo, super, endless jump/hook, jetpack, no-collision, no-hook, tune zones, and rescue interactions when relevant.
5. Check save/load serialization if the new state should persist through team saves.
6. Check snapshot output if clients need to see the new state.

---

## 8. DDRace Rule Workflow

DDRace behavior is map-driven and team-sensitive. Avoid “simple” rule changes that ignore teams.

Important distinction: `IGameController::HandleCharacterTiles` is a no-op default implementation. The actual DDNet/DDRace tile behavior lives in `CGameControllerDDNet::HandleCharacterTiles`. If a custom mode inherits directly from `IGameController`, it does not automatically get DDRace start/finish/solo/team tile behavior.

Before editing DDRace rules:

```sh
rg "DDRace|CGameControllerDDNet|HandleCharacterTiles|OnCharacter|Start|Finish|Checkpoint" src/game/server src/game
rg "CGameTeams|TeamState|TeamMask|SetCharacterTeam|m_Team|m_DDRaceState|m_StartTime" src/game/server src/game
```

Checklist:

1. Is the behavior per-character, per-player, per-team, or global?
2. Does it apply to team 0?
3. Does it apply to locked teams?
4. Does it apply to solo/super/practice?
5. Does it affect start, finish, checkpoints, saves, rescue, or rank validity?
6. Does it need a broadcast/chat message?
7. Does it affect spectators, paused players, dead players, or dummies?
8. Does it affect official scoring eligibility?

Prefer changing the smallest rule-level function that already owns similar behavior.

---

## 9. Tile and Collision Workflow

Tile behavior can be map-format sensitive. Do not casually add or renumber tile constants.

Before editing tile behavior:

```sh
rg "TILE_|ENTITY_|HandleTiles|HandleCharacterTiles|GetTile|GetIndex|GetPureMapIndex|GetFrontTileIndex" src/game src/game/server
rg "Tele|Speedup|Switch|Tune|Front|Collision" src/game src/game/server
```

Decide whether the task is:

1. Reinterpreting an existing tile.
2. Adding behavior to an existing tile.
3. Adding a new tile constant.
4. Changing collision/map parsing.
5. Changing editor support.
6. Changing client prediction or rendering.

Rules:

1. Do not renumber existing tiles.
2. If adding a tile, inspect map item definitions, collision loading, editor support, and client-side awareness.
3. If changing tile behavior, inspect both character tile handling and controller tile handling.
4. Distinguish `IGameController::HandleCharacterTiles` from `CGameControllerDDNet::HandleCharacterTiles`: the base controller does nothing; DDNet/DDRace implements real tile rules.
5. If extending DDRace behavior, call or deliberately replace `CGameControllerDDNet::HandleCharacterTiles`. If making a clean-slate mode, do not assume DDRace tiles are active.
6. Check front layer, switch layer, tune layer, tele layer, speedup layer, and map config interactions.
7. Check whether the client predicts or displays this tile behavior.

---

## 10. Teams, Save, and Race State

DDRace team state affects many features. `CGameTeams` is owned by `IGameController`; controller code should use `Teams()`, while non-controller code should follow existing nearby access patterns rather than constructing a separate team manager.

Before editing team-related behavior:

```sh
rg "CGameTeams|Team|TeamState|SaveTeam|LoadTeam|CSaveTeam|CSaveTee|CanSave|BlocksSave" src/game/server src/game
rg "Practice|Solo|Super|Rescue|Pause|Spectator|Finish|Start" src/game/server src/game
```

Checklist:

1. Is this state stored on `CPlayer`, `CCharacter`, `CGameTeams`, controller, or score/save objects?
2. Should it survive death?
3. Should it survive pause?
4. Should it survive team save/load?
5. Should it block saving?
6. Should it affect rank validity?
7. Should it be visible to teammates only?
8. Should it affect team masks or collision masks?

For new mod state, decide explicitly whether it is:

```text
temporary tick state
per-life character state
per-client player state
per-team race state
persistent database state
map-derived state
```

---

## 11. Score and Database Workflow

Never block the game tick thread with SQL or slow I/O.

Before editing score/database behavior:

```sh
rg "CScore|CScoreWorker|ISqlResult|ISqlData|Database|SQL|Exec|Thread|Save|Rank|Top" src/game/server src/engine/server
rg "m_Completed|atomic|Result|Request|ConnectionPool|IDbConnection" src/game/server src/engine/server
```

Rules:

1. Find the existing async request/result pattern.
2. Put blocking SQL in worker/database code, not in character/controller/entity tick.
3. Consume completed results on the main/game thread using existing patterns.
4. Handle player disconnects safely.
5. Handle name/auth/account identity according to nearby code.
6. Rate-limit player-triggered DB commands if similar commands do.
7. Preserve schema compatibility.
8. Search for migrations/docs before changing stored data.
9. Report DB errors using existing chat/logging style.

When adding persistence:

1. Decide if it is rank, save/load, account, map metadata, stats, or admin data.
2. Reuse existing request/result structs if appropriate.
3. Add a new request/result struct only when necessary.
4. Add a public score API only if gameplay code needs it.
5. Add worker SQL.
6. Add main-thread result consumption.
7. Add config or command gating if needed.

---

## 12. Console Commands and Config Workflow

Before adding or changing commands:

```sh
rg "Console\(\)->Register|Register\(\"|Con[A-Z][A-Za-z0-9_]*\(" src/game/server src/engine
rg "CFGFLAG_SERVER|CFGFLAG_CHAT|CFGFLAG_GAME|CFGFLAG_SAVE|CFGFLAG_CLIENT" src
```

Command checklist:

1. Copy a nearby command with similar permission and argument behavior.
2. Pick flags based on existing commands.
3. Validate `ClientId`.
4. Validate target client ids.
5. Validate character/player existence.
6. Validate auth level when needed.
7. Avoid mutating gameplay in invalid lifecycle phases.
8. Use existing chat/broadcast/log helpers.
9. Add cooldown/rate-limit if the command is player-triggered and spam-prone.

Before adding config:

```sh
rg "MACRO_CONFIG_INT|MACRO_CONFIG_STR|MACRO_CONFIG_COL|g_Config|Config\(\)->" src/engine/shared src/game src/engine
```

Config checklist:

1. Use naming consistent with existing server variables.
2. Pick safe default/min/max values.
3. Pick correct flags.
4. Use save flag only if it should persist.
5. Add conchain/update behavior only if runtime changes need immediate effects.
6. Check whether map config can override it.
7. Check whether it should be server-only, client-only, or shared.

---

## 13. Snapshots and Protocol Workflow

Snapshots are per-client and compatibility-sensitive.

Before touching snapshots or protocol:

```sh
rg "Snap\(|SnapNewItem|CNetObj_|CNetMsg_|NETOBJ|NETMSG|generated|protocol" src datasrc
rg "GetClientVersion|VERSION_DDNET|Sixup|0.7|protocol7|IsSixup" src datasrc
```

Rules:

1. Prefer existing net objects/messages when possible.
2. Do not hand-edit generated files unless current repository docs explicitly say to.
3. Find the source definitions and generator command in the current checkout.
4. Update both server producers and client consumers.
5. Version-gate new objects/fields/messages when old clients may receive them.
6. Check sixup/0.7 handling if relevant.
7. Check demo recording/playback if relevant.
8. Do not blindly index players in `Snap`; inspect how special demo/global snap client ids are handled nearby.

For custom server mod visuals:

1. First try to represent the visual with existing objects.
2. If existing objects are enough, avoid protocol changes.
3. If protocol changes are needed, make them isolated and version-aware.
4. Add client rendering/prediction support if the visual needs it.

---

## 14. Client Prediction Awareness

Even server-side mods may need client-side changes.

Check prediction when changing:

```text
movement
hook
collision
weapons
freeze
tile effects
tuning
jump behavior
teleport-like behavior
velocity changes
state that affects local controls
```

Search:

```sh
rg "Predict|Prediction|Antiping|CCharacterCore|CWorldCore|m_Predicted|m_aClients|OnPredict" src/game/client src/game
rg "<server state or function name>" src/game/client src/game
```

Rules:

1. Shared physics changes may already affect both server and client, but still inspect call sites.
2. Server-only character changes may require client prediction mirror logic.
3. If prediction is not updated, the mod may still work server-side but feel jittery or wrong locally.
4. For pure server-side/admin mechanics, client prediction may not matter.
5. For visual-only mechanics, snapshot/rendering may be enough.

---

## 15. Map Editor Awareness

If a mod introduces mapper-facing behavior, check editor support.

Before changing map-visible behavior:

```sh
rg "CEditor|Layer|Tile|Quad|Envelope|MapItem|TILE_|ENTITY_" src/game src
```

Checklist:

1. Can mappers place this behavior?
2. Does the editor show the correct tile/entity name?
3. Does map save/load preserve it?
4. Does the change break old maps?
5. Is it a real map format change or just gameplay interpretation?
6. Does the client need visual hints?

Do not change map format casually.

---

## 16. Common Modding Tasks

### A. Add a new gameplay rule

1. Search for similar rule.
2. Identify owner: character, controller, teams, entity, collision, score, or config.
3. Trace tick flow and state ownership.
4. Implement the smallest change.
5. Check DDRace team/solo/super/practice/save implications.
6. Check prediction if movement-visible.
7. Build server.

### B. Add a new entity

1. Search existing entity patterns.
2. Inspect base entity lifecycle in current checkout.
3. Copy a close entity’s construction, insertion, tick, snap, reset, and cleanup style.
4. Decide whether a new entity type is necessary.
5. Add spawn path through map/controller/command.
6. Add snapshot only if clients need to see it.
7. Check prediction if it affects movement or hits.
8. Build server.

### C. Add a command

1. Search similar server/chat/RCON command.
2. Copy handler style.
3. Validate args, client id, auth, target, character state.
4. Add config variables only if needed.
5. Add feedback messages.
6. Build server.

### D. Add a config variable

1. Search nearby config variable.
2. Add variable using existing macro style.
3. Pick flags/default/min/max.
4. Use existing access style.
5. Add conchain/update handling only if required.
6. Build affected target.

### E. Change physics

1. Decide shared core vs server-only behavior.
2. Search both server and client prediction.
3. Use tuning/config where appropriate.
4. Check hook, jump, freeze, collision, tune zones, solo, super.
5. Build server and client if shared/prediction code changed.

### F. Add tile behavior

1. Search existing tile behavior.
2. Decide if this needs a new tile or reuses existing data.
3. Avoid renumbering.
4. Update collision/controller/character/editor/client only where needed.
5. Check old maps.
6. Build affected targets.

### G. Add persistence

1. Search similar score/database request.
2. Follow async pattern.
3. Add worker SQL.
4. Add main-thread result handling.
5. Handle disconnects/failures.
6. Check schema compatibility.
7. Build server and run DB-related tests if available.

### H. Add networked visual/state

1. Search existing snap objects.
2. Prefer existing object/message types.
3. For custom server mod visuals, first try existing server-visible objects/messages such as laser, projectile, pickup, sound events, emotes, broadcasts, or chat.
4. If protocol must change, find source definition and generator command.
5. Regenerate using current repo workflow.
6. Update server and client.
7. Version-gate.
8. Build server and client.

### I. Create a new game mode

Use this when adding a new `sv_gametype` mode or a custom controller.

Do not assume Teeworlds-style game mode registration exists. Inspect the current checkout first.

```sh
rg "CGameControllerMod|mod\.h|mod\.cpp|m_SvGametype|sv_gametype|new CGameController" src/game/server src/engine/shared CMakeLists.txt
rg "class IGameController|class CGameControllerDDNet|class CGameControllerMod|HandleCharacterTiles|OnCharacterSpawn|OnCharacterDeath" src/game/server
rg "GameController\(\)|Controller\(\)|Teams\(\)|GameServer\(\)->Score|Score\(\)" src/game/server
```

#### Template and inheritance

Current DDNet versions include a ready-to-use game mode template:

```text
src/game/server/gamemodes/mod.cpp
src/game/server/gamemodes/mod.h
```

Verify these files exist in the current checkout. If they exist, copy this template rather than starting from scratch.

Typical inheritance options:

```text
IGameController            (src/game/server/gamecontroller.h)
  ├─ CGameControllerDDNet  (src/game/server/gamemodes/ddnet.h)
  └─ CGameControllerMod    (src/game/server/gamemodes/mod.h)  ← template, if present
```

Use `IGameController` for a clean-slate mode.
Use `CGameControllerDDNet` when the mode should keep DDNet/DDRace scoring, teams, start/finish handling, and tile behavior.

`IGameController` is not a pure abstract interface. It provides many default behaviors, including spawn point handling, default spawn behavior, game info snapshots, join/leave messages, warmup/game-over ticking, and activity checks. Do not ignore these defaults.

#### Activation mechanism

Find controller creation in the current checkout. In current DDNet, `CGameContext::OnInit()` selects the controller based on `Config()->m_SvGametype` / `sv_gametype`, with logic similar to:

```cpp
if(!str_comp(Config()->m_SvGametype, "mod"))
	m_pController = new CGameControllerMod(this);
else
	m_pController = new CGameControllerDDNet(this);
```

To add a mode, extend this branch with the new controller and a new `sv_gametype` string. Add the include for the new header in the same file.

#### Step-by-step

1. Copy the template files.
   - Copy `src/game/server/gamemodes/mod.cpp` and `mod.h` if present.
   - Rename the files and class, for example `CGameControllerMyMod`.
   - Update includes and include guards or `#pragma once` style according to nearby files.

2. Set the visible game type string in the constructor.

```cpp
m_pGameType = g_Config.m_SvTestingCommands ? "TestMyMod" : "MyMod";
```

Avoid reserved or misleading game type strings such as `"DDraceNetwork"`, `"TestDDraceNetwork"`, `"DM"`, `"TDM"`, and `"CTF"` unless the mode intentionally behaves like them.

3. Set game flags deliberately.

```cpp
m_GameFlags = 0;                         // no team/race flag
m_GameFlags = GAMEFLAG_TEAMS;            // two-team style mode
m_GameFlags = protocol7::GAMEFLAG_RACE;  // race-style mode, used by DDNet/DDRace
```

Verify the correct flag constants in the current checkout before using them.

4. Register the controller in `CGameContext::OnInit()`.

```cpp
if(!str_comp(Config()->m_SvGametype, "mymod"))
	m_pController = new CGameControllerMyMod(this);
else if(!str_comp(Config()->m_SvGametype, "mod"))
	m_pController = new CGameControllerMod(this);
else
	m_pController = new CGameControllerDDNet(this);
```

5. Add the new `.cpp` file to the build system.

Search the current build configuration before editing:

```sh
rg "gamemodes/.+\.cpp|mod\.cpp|ddnet\.cpp|CGameControllerMod" CMakeLists.txt src scripts
```

6. Override only what the mode needs.

Always call the base implementation unless intentionally replacing it.

| Method | Default behavior / owner | Override when |
|---|---|---|
| `Tick()` | `IGameController` handles warmup, game-over timer, and activity checks | adding per-tick game logic; usually call `IGameController::Tick()` or the chosen base |
| `Snap(int SnappingClient)` | sends required game info snapshots | custom scoreboard/game state; call base first unless replacing snapshots deliberately |
| `OnCharacterSpawn(CCharacter*)` | default spawn equipment/state | custom weapons, health, armor, or per-life state |
| `OnCharacterDeath(CCharacter*, CPlayer*, int)` | default death handling | scoring on kill, infection, respawn delay, team effects |
| `HandleCharacterTiles(CCharacter*, int MapIndex)` | `IGameController` base does nothing; `CGameControllerDDNet` has DDRace tile rules | reacting to custom tiles or extending/replacing DDRace tile behavior |
| `OnEntity(int, int x, int y, int Layer, int Flags, bool Initial, int Number)` | registers normal spawn points | spawning custom map entities; call `IGameController::OnEntity()` first if spawn points should still work |
| `OnPlayerConnect(CPlayer*)` | join behavior and messages | initialize per-player mod state or send welcome messages |
| `OnPlayerDisconnect(CPlayer*, const char*)` | leave behavior and cleanup | clean up per-player mod state |
| `OnReset()` | resets round/player state | reset round state, custom entities, counters, waves, bases |
| `DoTeamChange(CPlayer*, int, bool)` | team movement rules | custom team validation or side effects |
| `CanSpawn(int Team, vec2*, int ClientId)` | evaluates spawn points | custom spawn rules |
| `IsValidTeam(int)` | validates default teams | restrict or expand valid team numbers |
| `GetTeamName(int)` | returns default team names | custom team names |
| `SnapPlayerScore(int, CPlayer*)` | default score display | show kills, points, coins, or custom score |
| `SnapPlayerTime(int, CPlayer*)` | default time display | show race/finish time or hide custom mode time |

7. Access `CGameTeams` correctly.

`CGameTeams` is owned by `IGameController` as a private member. Controller subclasses should use:

```cpp
Teams() // returns CGameTeams&
```

If the mode does not need DDRace team semantics, ignore `Teams()` rather than creating a separate `CGameTeams`.

8. Access `CScore` correctly.

`CScore` is owned by `CGameContext`, not by `IGameController`.

Use:

```cpp
GameServer()->Score()
```

If the mode inherits from `CGameControllerDDNet`, check whether a `Score()` convenience method already exists. Clean-slate modes usually do not need `CScore` unless they intentionally use DDNet persistence.

9. Add console commands only through the existing console pattern.

Search before adding commands:

```sh
rg "Console\(\)->Register|Register\(\"|Con[A-Z]" src/game/server src/engine
```

Typical pattern:

```cpp
GameServer()->Console()->Register("my_cmd", "s[arg]", CFGFLAG_SERVER, ConMyCmd, this, "Help text");
```

Validate client id, target players, auth, and character existence.

10. Document activation.

Document the `sv_gametype` string for server operators, for example:

```cfg
sv_gametype mymod
```

#### Checklist

- [ ] Confirmed the current checkout has or lacks `CGameControllerMod` template.
- [ ] Class created in `src/game/server/gamemodes/` following nearby style.
- [ ] New `.cpp` file added to the current build system.
- [ ] `m_pGameType` set to a unique, non-reserved string.
- [ ] `m_GameFlags` set appropriately for the mode.
- [ ] Branch added in `CGameContext::OnInit()` or the current controller factory location.
- [ ] Include for the new header added where the controller is constructed.
- [ ] `Tick()` calls the correct base unless deliberately replacing warmup/game-over/activity behavior.
- [ ] `Snap()` calls the correct base unless deliberately replacing required game info snapshots.
- [ ] `OnEntity()` calls `IGameController::OnEntity()` if normal spawn points should still work.
- [ ] `OnCharacterSpawn()` gives correct weapons, health, armor, and per-life state.
- [ ] `OnReset()` handles custom round state and entity cleanup.
- [ ] No DDRace-specific state is assumed if not inheriting from `CGameControllerDDNet`.
- [ ] `CGameTeams` is accessed through `Teams()` from controller code.
- [ ] `CScore` is accessed through `GameServer()->Score()` or an existing convenience method.
- [ ] Build: `cmake --build build --target DDNet-Server`, or the verified server target for this checkout.
- [ ] Manual test: start server with `sv_gametype <your_type_name>`.

#### Common pitfalls

- Forgetting to call the base `Tick()` can break warmup, game-over, and activity checks.
- Forgetting to call `IGameController::OnEntity()` can leave spawn points unregistered, so players cannot spawn.
- Forgetting to call the base `Snap()` can break required game info snapshots and HUD/client state.
- `IGameController::HandleCharacterTiles` does nothing. If the mode needs DDNet/DDRace tiles, inherit from `CGameControllerDDNet` or call/re-implement its tile logic deliberately.
- `CGameTeams` is owned by `IGameController`, not `CGameContext`. Do not create an unrelated team manager unless the mode intentionally replaces DDNet team semantics.
- Adding a new `.cpp` file without adding it to the build system causes compile/link failures.
- Copying DDRace behavior into a clean-slate mode can accidentally preserve scoring/save/team restrictions that the custom mode does not want.


---

## 17. Rebuilder Builder and Breaking Mode Index

This checkout contains a custom server-side building system. Always inspect current code before editing; the local builder/breaking files are actively modified.

### Activation and Build Wiring

Key files:

```text
CMakeLists.txt
src/game/server/gamecontext.cpp
src/game/server/gamemodes/builder.h
src/game/server/gamemodes/builder.cpp
src/game/server/gamemodes/breaking.h
src/game/server/gamemodes/breaking.cpp
src/game/server/entities/previewable_entity.h
src/game/server/entities/previewable_entity.cpp
src/game/server/entities/builder_block.h
src/game/server/entities/builder_block.cpp
src/game/server/entities/demolish_preview.h
src/game/server/entities/demolish_preview.cpp
src/game/server/entities/block_selector.h
src/game/server/entities/block_selector.cpp
src/game/server/entities/door.h
src/game/server/entities/door.cpp
```

Current controller selection is in `CGameContext::OnInit()`: `sv_gametype builder` creates `CGameControllerBuilder`, and `sv_gametype breaking` creates `CGameControllerBreaking`. `gamecontext.cpp` also intercepts vote messages while no vote is active: in Builder/TestBuilder/Breaking/TestBreaking, F3 input is represented as an affirmative vote and dispatched to `CGameControllerBuilder::HandleF3Input()`.

`CMakeLists.txt` must include the custom entity and gamemode files under the server source list:

```text
entities/builder_block.*
entities/builderpreview.*
entities/demolish_preview.*
entities/block_selector.*
gamemodes/builder.*
gamemodes/breaking.*
```

### Class Hierarchy

```text
IGameController
  CGameControllerDDRace
    CGameControllerBuilder
      CGameControllerBreaking

CEntity
  CPreviewableEntity
    CBuilderBlock
    CDemolishPreview
    CBlockSelector
  CDoor
```

Builder keeps DDRace behavior by calling `CGameControllerDDRace` from spawn/connect/disconnect/tick paths. Breaking inherits Builder and overrides only the policy layer: freeze-tile initialization, per-team visibility, placement override, demolish semantics, score display, reset, disconnect cleanup, and finish message.

### Builder Player Flow

Important per-player state lives in `CGameControllerBuilder`:

```text
m_aPlayerInBuildMode
m_aPlayerInDemolishMode
m_aPlayerSelectionStage
m_aPlayerSelectedBlockType
m_aPlayerLockedPosition
m_aPlayerPendingAngle
m_aPlayerPendingForce
m_vpPlayerPreviewEntities
m_aPlayerLastPlacePos
m_aPlayerBlockCount
m_aPlayerRemainBlocks
```

Weapon switching drives modes:

- Gun enters build mode and creates a `CBuilderBlock` preview.
- Hammer enters demolish mode and creates a `CDemolishPreview`.
- F3 toggles selection mode through the vote-message hook in `CGameContext::OnMessage()`.
- Selection mode freezes the character at `m_aPlayerLockedPosition` while `CBlockSelector` entities are shown in an arc.
- Selecting SPEEDUP (`BlockType == 3`) goes through angle and speed stages before recreating the build preview.

`/remain` is registered in the Builder constructor and toggles whether a player's placed blocks are removed on disconnect.

### Builder Block Types

`CBuilderBlock::s_BlockConfigs` is the source of truth for block type metadata and behavior:

- `0`: NOHOOK, blue, collision, door laser, no special behavior.
- `1`: FREEZE, red, collision, freeze behavior is centralized in `CGameControllerBuilder::Tick()`.
- `2`: HOOK, green, collision, creates a hookable door collision.
- `3`: SPEEDUP, yellow arrow rendering, no group merging, applies velocity in `CSpeedupBlockBehavior::OnTick()`.

All placement uses 32x32 grid centers. `CBuilderBlock::SnapToGrid()` converts arbitrary positions to `x * 32 + 16`, `y * 32 + 16`. The controller keeps an O(1) spatial index:

```text
m_BlockGrid
GridKey(gx, gy)
PosToGridKey(Pos)
RegisterBlock()
UnregisterBlock()
GetBlockAtGrid()
GetBlockAtPos()
IsBlockValid()
```

### Placement, Demolition, and Door Collision

Placement flow:

```text
CPreviewableEntity::ConfirmPlacement()
  -> CBuilderBlock::OnPlaced()
     -> CGameControllerBuilder::OnBuilderBlockPlaced(ClientId, Pos, pBlock)
        -> CreateDoorForBlock()
        -> MarkBlockGroupDirty()
        -> CreateBuilderBlockPreview()
     -> RegisterBlock() only when OnBuilderBlockPlaced returns true
```

`OnBuilderBlockPlaced()` returns `bool` so Breaking can re-enable an existing block for a team without registering a duplicate entity.

Demolish flow:

```text
CDemolishPreview::OnPlaced()
  -> optional RemoveDoorForBlock()/ClearBlockOutline()/SetBlockGroupsDirty()
  -> optional CBuilderBlock::Reset()
  -> CGameControllerBuilder::OnBuilderBlockDemolished()
```

The policy hooks are virtual:

```text
IsBlockVisibleTo()
IsBlockVisibleToSnap()
CanPlaceBlockAt()
CanOverrideExistingBlock()
ShouldDestroyBlockOnDemolish()
CanDemolishBlockAt()
OnBuilderBlockPlaced()
OnBuilderBlockDemolished()
```

Use these hooks for mode-specific behavior instead of adding Breaking checks inside entity classes.

### Group Rendering

Builder merges adjacent non-SPEEDUP blocks into visual groups:

```text
m_DirtyBlocks
m_GroupData
m_BlockGroupId
m_BlockOutlines
m_BlockRenderStates
UpdateBlockGroupsIncremental()
FindConnectedGroup()
FindAndMergeOuterEdges()
ApplyGroupRenderState()
```

`MAX_DIRTY_BLOCKS_PER_TICK` throttles incremental updates. A group has one leader that owns outline lasers; other members switch to member render state and free their individual laser ids.

### Breaking Mode Model

Breaking converts original freeze tiles into system-owned builder blocks after warmup:

```text
CGameControllerBreaking::Tick()
  -> if !m_bInitialized && !m_Warmup: InitializeBlocks()
```

`InitializeBlocks()` scans both game and front layers for `TILE_FREEZE`, `TILE_DFREEZE`, and `TILE_LFREEZE`. Each freeze grid position is stored in:

```text
m_OriginalFreezePositions
m_PosBlockMask
```

`m_PosBlockMask[gridKey]` is a team visibility bitset: bit `T == 1` means DDRace team `T` still has the block at that position. `ALL_TEAMS_MASK` enables bits 1..63 and leaves bit 0 disabled.

Breaking behavior:

- System blocks are owner `SERVER_DEMO_CLIENT`.
- Visibility for system blocks is decided by `IsBlockVisibleToSnap()` plus `m_PosBlockMask`.
- A team can demolish a system block only when its bit is set.
- Demolishing clears that team's bit and increments `m_aTeamDemolishCount[Team]`.
- If a mask becomes zero, the physical block entity is finally reset and removed from the grid.
- Placing on an original freeze position can fill a team-specific hole by setting that team's bit.
- `OnBuilderBlockPlaced()` returns `false` when it only re-enables an existing block mask, preventing duplicate registration.
- Breaking overrides `Snap()` to remove `GAMEINFOFLAG_TIMESCORE`, so scoreboard values show integer demolish counts instead of race time formatting.

Breaking score/finish semantics:

```text
Tick(): pPlayer->m_Score = m_aTeamDemolishCount[Team]
GetFinishMessage(): reports demolished block count
```

### Risk Checklist for Builder/Breaking Changes

- Any new block type must update `CBuilderBlock::s_BlockConfigs`, `CBlockSelector::s_BlockConfigs`, selector UI, behavior factory, rendering, and group/door policy.
- Placement changes should pass through `CanPlaceBlockAt()` and `CanOverrideExistingBlock()` so Breaking keeps team-fill behavior.
- Demolition changes should preserve `ShouldDestroyBlockOnDemolish()`; Breaking relies on not destroying the entity until all team bits are gone.
- Visibility changes must update both block snap and door snap paths; `CDoor::Snap()` delegates to `IsBlockVisibleToSnap()`.
- Grid keys are based on integer division of world coordinates. Keep positions snapped to 32x32 centers before calling `PosToGridKey()`.
- Builder block destructors unregister from `m_BlockGrid`, invalidate groups, remove doors, and decrement owner count. Avoid manual deletion paths that bypass entity reset/destruction.
- Breaking uses `Teams().m_Core.Team(ClientId)`, not always `GetDDRaceTeam(ClientId)`. Be deliberate if changing team semantics.
- F3 behavior depends on the vote-message interception path; changing voting or gametype strings can break selection mode.
- `CGameContext::OnMessage()` casts the controller to `CGameControllerBuilder` for both Builder and Breaking; only do this while all matched gametypes inherit Builder.
- Rebuild server after signature changes to virtual hooks; stale overloads around `OnBuilderBlockPlaced()` are easy compile traps.

---

## 18. Pitfalls to Actively Check

Before finalizing any mod patch, scan this list:

- Did I verify the current code instead of trusting memory?
- Is this server truth or client prediction?
- Did I put gameplay in the right layer?
- Did I accidentally add blocking work to the game tick?
- Did I handle paused/dead/spectator/dummy players?
- Did I distinguish `CPlayer` from physical character state?
- Did I check team 0, solo, super, practice, locked teams, and save/load?
- If this is a non-DDRace mod fork, did I identify which DDRace systems are intentionally kept or bypassed instead of preserving DDRace behavior blindly?
- Did I check tile/front/switch/tune/tele/speedup layer interactions?
- Did I distinguish base `IGameController` no-op tile handling from `CGameControllerDDNet` tile handling?
- Did I avoid renumbering map tiles or changing map format unnecessarily?
- Did I avoid hand-editing generated protocol files?
- Did I version-gate new network-visible data if needed?
- Did I check sixup/old-client/demo behavior if touching protocol or snapshots?
- Did I check editor support for mapper-facing features?
- Did I check config flags/defaults/ranges/save behavior?
- If adding a game mode, did I register it through the current `sv_gametype` / controller creation path and add it to the build system?
- Did I follow existing construction/destruction/insertion patterns for entities?
- Did I run the narrowest useful build/test?

---

## 19. Build and Verification

Before claiming success, inspect current repo docs/scripts:

```sh
rg "cmake --build|DDNet-Server|DDNet|ctest|integration|clang-format|clang-tidy|pytest|ninja" README.md docs scripts .github CMakeLists.txt
```

Use the narrowest relevant checks.

Typical possibilities, only after verifying current setup:

```sh
cmake --build build --target DDNet-Server
cmake --build build --target DDNet
ctest --test-dir build --output-on-failure
```

Guidance:

| Change | Minimum useful check |
|---|---|
| server-only gameplay | build server |
| shared physics | build server and client |
| protocol/generated code | regenerate, build server and client |
| client prediction/rendering | build client |
| score/database | build server, run available DB/integration tests |
| map/editor support | build editor/client target if separate |

If checks cannot be run, say so clearly and explain why.

---

## 20. Final Response Format

After making code changes, respond with:

```text
Subsystem:
Changed files:
Behavior:
Implementation notes:
Compatibility notes:
Checks run:
Checks not run:
```

Keep the summary factual. Do not claim behavior is verified unless a build/test/manual check was actually run.
