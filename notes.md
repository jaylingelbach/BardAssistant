# Deck Manager Refactor — Plan

## Branch
Start after `feature/e-ink-menu` is merged.

## Steps (in order)

1. **Move `PendingAction` into `deckTypes.h`**
   - Currently defined in `lib/insults/insults.h`
   - Belongs alongside `DeckEntry` as shared vocabulary for all decks
   - Update `insults.h` to include `deckTypes.h` and remove its own definition

2. **Create `lib/deckManager/`** — thin coordination layer
   - Owns which deck is currently active (`DeckId` enum: `Insults`, `Bardic`, etc.)
   - Public interface mirrors what `main.cpp` already calls:
     - `deckManagerInit(DeckId)`
     - `deckManagerHasAny()`
     - `deckManagerGetCurrentText()`
     - `deckManagerStartOperation(PendingAction, uint32_t now)`
     - `deckManagerPoll(uint32_t now)`
     - `deckManagerPersistForSleep()`
     - `deckManagerSetActive(DeckId)`
   - No display or storage logic — just routes to the active deck module

3. **Refactor `insults.cpp` to remove internal display calls**
   - `renderTitleScreen` and `renderInsultById` currently call `displayRenderInsult` directly
   - Pull those out — `main.cpp` already handles rendering via `onOperationCompleted`
   - Internal renders are redundant and break separation of concerns
   - `insultsInit` return type: change from `bool` to `void`
     (current bool conflates "init succeeded" with "did it render")

4. **Wire `main.cpp` through the deck manager**
   - Replace all direct `insultsInit`, `insultsHasAny`, `insultsGetCurrentText`,
     `insultsStartOperation`, `insultsPoll`, `insultsPersistForSleep` calls
     with `deckManager*` equivalents
   - `selectInsultsDeck()` action calls `deckManagerSetActive(DeckId::Insults)`

5. **Add Bardic Inspiration deck** (`lib/bardic/`)
   - Mirrors insults module structure
   - Different JSON file path, own NVS namespace
   - CRUD exposed for web UI (routes go directly to module, not through manager)

## Design rules
- Manager returns data (`const char*` / `DeckEntry`), `main.cpp` renders — no display dependency in manager
- Each deck module owns its file, NVS, nav state, ring buffer, shuffle, CRUD
- Web UI CRUD bypasses manager and calls deck modules directly
- Matches the `networkManager` pattern already in the codebase
