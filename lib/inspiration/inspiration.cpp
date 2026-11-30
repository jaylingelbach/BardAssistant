#include "inspiration.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Preferences.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "log.h"
#include "persist_keys.h"

// ============================================================================
// INTERNAL TYPES
// ============================================================================

enum class RenderReason : uint8_t {
  Boot,
  OperationStart,
  OperationComplete,
  UserTap,
  Wake,
  Deleted
};

enum class OperationPhase : uint8_t { Idle, Waiting };

// ============================================================================
// MODULE CONFIGURATION
// ============================================================================

// -----------------------------------------------------------------------------
// Persistent state configuration
// -----------------------------------------------------------------------------

// Non-volatile storage (NVS) namespace + magic marker for saved-state
// validation.
static constexpr uint32_t NVS_MAGIC = 0xDEADBEEF;

// -----------------------------------------------------------------------------
// Operation configuration
// -----------------------------------------------------------------------------

// Minimum duration for Random/Next/Prev operations, keeping the LED active
// while the e-ink display refreshes.
static constexpr uint32_t OPERATION_DURATION_MS = 800;

// -----------------------------------------------------------------------------
// History configuration
// -----------------------------------------------------------------------------

static constexpr size_t HISTORY_CAP = 50;

// ============================================================================
// MODULE STATE
// ============================================================================

// -----------------------------------------------------------------------------
// Deck data
// -----------------------------------------------------------------------------

std::vector<DeckEntry> inspirations;

// -----------------------------------------------------------------------------
// Active deck state
// -----------------------------------------------------------------------------

static std::vector<uint32_t> deck;
static size_t deckPosition = 0;

// -----------------------------------------------------------------------------
// Operation state
// -----------------------------------------------------------------------------

static PendingAction pendingAction = PendingAction::None;
static OperationPhase operationPhase = OperationPhase::Idle;

// Tracks whether Next produced a brand-new inspiration (vs just moving within
// history).
static bool operationIsNewInspiration = false;

static uint32_t operationStartedAt = 0;
static uint32_t pendingInspirationId = 0;

// ============================================================================
// PERSISTENT STATE (RTC)
// ============================================================================
//
// RTC_DATA_ATTR values survive deep sleep resets, but NOT power cycles.
// That’s fine for “fast resume” style state; we still persist to NVS for
// reliability across deeper resets / edge cases.
//
// If you add more state that should survive deep sleep, this is where it goes.
// ============================================================================

static RTC_DATA_ATTR uint32_t history[HISTORY_CAP] = {0};

static RTC_DATA_ATTR size_t historyHead =
    0;  // physical write index (next append), where the newest history entry is
        // stored physically.

static RTC_DATA_ATTR size_t historySize =
    0;  // number of valid entries (0..HISTORY_CAP), how many valid entries are
        // in history

static RTC_DATA_ATTR size_t historyPosition =
    0;  // logical cursor (0=oldest .. size-1=newest), where you currently are
        // when navigating Prev/Next

static RTC_DATA_ATTR uint32_t currentInspirationId = 0;

// ============================================================================
// JSON / FILE STORAGE HELPERS
// ============================================================================
//
// These functions know how to read/write JSON files.
//
// They should NOT contain deck behavior, HTTP behavior, or UI behavior.
// If you add another JSON-backed deck in the future, this is where shared
// file-level functionality belongs.
// ============================================================================

/**
 * @brief Loads inspiration entries from a JSON array stored in LittleFS.
 *
 * @param path Path to the JSON file.
 * @return std::vector<DeckEntry> Parsed entries, or an empty vector if the file
 * cannot be opened or parsed.
 */
static std::vector<DeckEntry> readJsonFile(const char* path) {
  File file = LittleFS.open(path, "r");

  if (!file) {
    LOG_ERROR("[inspirations] Failed to open JSON file.");
    return {};
  }

  JsonDocument doc;
  std::vector<DeckEntry> deckEntries;

  DeserializationError error = deserializeJson(doc, file);
  file.close();

  if (error) {
    LOG_ERROR("[inspirations] Invalid JSON.");
    return deckEntries;
  }

  JsonArray arr = doc.as<JsonArray>();

  for (JsonObject entry : arr) {
    const char* text = entry["text"];

    if (!text || text[0] == '\0') {
      LOG_WARN("[inspirations] Skipping entry with missing text.");
      continue;
    }

    uint32_t id = entry["id"];
    const char* source = entry["source"] | "unknown";

    deckEntries.emplace_back(id, text, source);
  }

  LOG_DEBUG_PRINT("deckEntries size: ");
  LOG_DEBUG_RAW(deckEntries.size());

  return deckEntries;
}

/**
 * @brief Serializes a deck to a JSON file with backup and failure recovery.
 *
 * @param path Destination file path.
 * @param deck Entries to serialize.
 * @return `true` if the file is saved successfully, `false` otherwise.
 */
static bool saveJsonFile(const char* path, const std::vector<DeckEntry>& deck) {
  // Write to a temp file first so the primary file is never truncated before
  // we know serialization succeeded.
  String tmpPath = String(path) + ".tmp";
  String bakPath = String(path) + ".bak";

  File file = LittleFS.open(tmpPath.c_str(), "w");

  if (!file) {
    LOG_ERROR("[inspirations] Failed to open temp file for writing.");
    return false;
  }

  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();

  for (const DeckEntry& card : deck) {
    JsonObject obj = arr.add<JsonObject>();
    obj["id"] = card.id;
    obj["text"] = card.text;
    obj["source"] = card.source;
  }

  if (doc.overflowed()) {
    LOG_ERROR("[inspirations] JSON document overflowed during construction.");
    file.close();
    LittleFS.remove(tmpPath.c_str());
    return false;
  }

  const size_t expectedBytes = measureJson(doc);
  const size_t writtenBytes = serializeJson(doc, file);

  if (writtenBytes != expectedBytes) {
    LOG_ERROR("[inspirations] Failed to serialize JSON to temp file.");
    file.close();
    LittleFS.remove(tmpPath.c_str());
    return false;
  }

  file.close();

  // Keep the previous file as a backup before replacing it.
  if (LittleFS.exists(path)) {
    if (LittleFS.exists(bakPath.c_str())) {
      LittleFS.remove(bakPath.c_str());
    }

    if (!LittleFS.rename(path, bakPath.c_str())) {
      LOG_ERROR("[inspirations] Failed to back up existing file.");
      LittleFS.remove(tmpPath.c_str());
      return false;
    }
  }

  if (!LittleFS.rename(tmpPath.c_str(), path)) {
    LOG_ERROR("[inspirations] Failed to rename temp file to primary.");

    // Attempt to restore the backup so the deck isn't lost.
    if (LittleFS.exists(bakPath.c_str())) {
      LittleFS.rename(bakPath.c_str(), path);
    }

    return false;
  }

  return true;
}

// ============================================================================
// DECK ENTRY HELPERS
// ============================================================================
//
// These functions operate on individual DeckEntry objects.
//
// This is where helpers such as:
// - find by ID
// - generate ID
// - validate entry data
//
// should live.
// ============================================================================

/**
 * @brief Generates the next available inspiration identifier.
 *
 * @return uint32_t One greater than the highest identifier in the loaded
 * inspiration collection.
 */
static uint32_t generateNextId() {
  uint32_t highestId = 0;

  for (const DeckEntry& inspiration : inspirations) {
    if (inspiration.id > highestId) {
      highestId = inspiration.id;
    }
  }

  return highestId + 1;
}

/**
 * @brief Finds a bardic inspiration by its persistent identifier.
 *
 * @param entryId Identifier to locate.
 * @return An iterator to the matching entry, or `inspiration.end()` when no
 * entry matches.
 */
static std::vector<DeckEntry>::iterator findInspirationById(uint32_t entryId) {
  auto it = std::find_if(
      inspirations.begin(), inspirations.end(),
      [entryId](const DeckEntry& entry) { return entry.id == entryId; });

  if (it != inspirations.end()) {
    return it;
  }

  return inspirations.end();
}

// ============================================================================
// PUBLIC DATA ACCESS
// ============================================================================
//
// These functions expose read-only access to the inspiration collection without
// exposing the vector itself for modification.
// ============================================================================

/**
 * @brief Provides access to all loaded inspirations.
 *
 * @return const std::vector<DeckEntry>& Reference to the loaded inspiration
 * collection.
 */
const std::vector<DeckEntry>& inspirationsGetAll() { return inspirations; }

// ============================================================================
// DECK MECHANICS
// ============================================================================
//
// This section is concerned with the playable/randomized deck.
//
// IMPORTANT:
// `inspirations` = the actual persistent collection.
//
// `deck` = the shuffled collection of ids from `inspirations`.
//
// CRUD operations may need to interact with this section when the collection
// changes.
// ============================================================================

/**
 * @brief Populate the deck with IDs and shuffle it, resetting draw
 * position.
 *
 * The deck provides a simple “no immediate repeats until deck exhausted”
 * pattern.
 */
static void initDeck() {
  deck.resize(inspirations.size());

  if (inspirations.empty()) {
    return;
  }

  for (size_t i = 0; i < inspirations.size(); ++i) {
    deck[i] = inspirations[i].id;
  }

  for (size_t i = inspirations.size() - 1; i > 0; --i) {
    const long r = random(0, static_cast<long>(i + 1));  // 0..i

    const uint32_t tmp = deck[i];
    deck[i] = deck[r];
    deck[r] = tmp;
  }

  deckPosition = 0;
}

/**
 * @brief Draws the next inspiration ID from the shuffled deck.
 *
 * Rebuilds the deck when all entries have been drawn.
 *
 * @return uint32_t The selected inspiration id, or 0 when no inspirations are
 * loaded.
 */
static uint32_t drawFromDeck() {
  if (inspirations.size() == 0) {
    return 0;
  }

  if (deckPosition >= inspirations.size()) {
    // Remember the last drawn ID so we can avoid an immediate repeat.
    const uint32_t lastId =
        (deckPosition > 0 && deck.size() > 0) ? deck[deckPosition - 1] : 0;

    initDeck();

    // If the new deck's first entry matches the last drawn, swap it with the
    // second entry (when there are at least 2 inspirations).
    if (deck.size() >= 2 && deck[0] == lastId) {
      const uint32_t tmp = deck[0];
      deck[0] = deck[1];
      deck[1] = tmp;
    }
  }

  const uint32_t id = deck[deckPosition];

  deckPosition++;

  return id;
}

// ============================================================================
// HISTORY MECHANICS
// ============================================================================
//
// Previous / Next navigation lives here.
//
// This section should remain concerned with navigation history rather than
// persistence or HTTP.
// ============================================================================

/**
 * @brief Wraps an index within a modulus range.
 *
 * @param index Index to wrap.
 * @param mod Modulus defining the range; zero returns zero.
 * @return size_t Remainder of index divided by mod, or zero when mod is zero.
 */
static size_t wrapIndex(size_t index, size_t mod) {
  if (mod == 0) {
    return 0;
  }

  return index % mod;
}

/**
 * @brief Physical index of the “oldest” entry in the ring buffer.
 *
 * historyHead points to the next write position, so the oldest is:
 *   head - size (with wrap).
 */
static size_t historyOldestPhysicalIndex() {
  if (HISTORY_CAP == 0) {
    return 0;
  }

  return wrapIndex(historyHead + HISTORY_CAP - historySize, HISTORY_CAP);
}

/**
 * @brief Read a history entry by logical position (0..historySize-1).
 *
 * @param logicalPos Logical cursor position (0=oldest, size-1=newest).
 * @param outId Receives the stored inspiration ID.
 * @return true if found; false if history empty/out of range.
 */
static bool historyGetAtLogical(size_t logicalPos, uint32_t& outId) {
  if (HISTORY_CAP == 0 || historySize == 0) {
    return false;
  }

  if (logicalPos >= historySize) {
    return false;
  }

  const size_t oldest = historyOldestPhysicalIndex();
  const size_t physical = wrapIndex(oldest + logicalPos, HISTORY_CAP);

  outId = history[physical];

  return true;
}

/**
 * @brief Append an inspiration ID to the displayed-history ring buffer.
 *
 * Ring-buffer behavior:
 * - If history is not full, historySize grows.
 * - If history is full, the oldest entry is overwritten.
 *
 * After appending, historyPosition is set to the newest entry.
 */
static void appendToHistory(uint32_t id) {
  if (HISTORY_CAP == 0) {
    return;
  }

  history[historyHead] = id;

  historyHead = wrapIndex(historyHead + 1, HISTORY_CAP);

  if (historySize < HISTORY_CAP) {
    historySize++;
  }

  historyPosition = historySize - 1;
}

/**
 * @brief Removes every occurrence of an inspiration ID from navigation history.
 *
 * Rebuilds the ring buffer and moves its cursor to the current inspiration when
 * it remains in history, or to the newest remaining entry otherwise. The cursor
 * resets to zero when history becomes empty.
 *
 * @param id inspiration identifier to remove.
 * @return `true` if the identifier was present, or `false` if history was
 * unchanged.
 */
static bool removeFromHistory(uint32_t id) {
  // 1. Find the ID in the logical history and record its position.
  bool isHistoryIdFound = false;
  size_t deletedLogicalPosition;

  for (size_t i = 0; i < historySize; ++i) {
    uint32_t historyId;

    // Get the ID at this logical history position.
    if (historyGetAtLogical(i, historyId)) {
      // Check whether this is the ID being deleted.
      if (historyId == id) {
        // Record where the deleted ID is located in logical history.
        deletedLogicalPosition = i;
        isHistoryIdFound = true;

        // The ID was found, so there is no need to keep searching.
        break;
      }
    }
  }

  // 2. If the ID wasn't found in history, there is nothing to remove.
  if (!isHistoryIdFound) {
    return false;
  }

  // 3. Build a new linear representation of history,
  //    excluding the entry that is being deleted.
  std::array<uint32_t, HISTORY_CAP> tempHistory;
  size_t tempHistorySize = 0;

  for (size_t i = 0; i < historySize; ++i) {
    uint32_t historyId;

    // Get the ID at this logical history position.
    if (historyGetAtLogical(i, historyId)) {
      // Skip all occurrences of the deleted ID.
      if (historyId == id) {
        continue;
      }

      // Add the remaining ID to the temporary history.
      tempHistory[tempHistorySize] = historyId;
      tempHistorySize++;
    }
  }

  // 4. Reset the circular buffer so the rebuilt history
  //    starts at physical position 0.
  historySize = tempHistorySize;
  historyHead = tempHistorySize % HISTORY_CAP;

  // Copy the rebuilt history back into the circular buffer.
  for (size_t i = 0; i < tempHistorySize; ++i) {
    history[i] = tempHistory[i];
  }

  // 5. Reposition the cursor to where currentInspirationId now sits in the
  // rebuilt
  //    history. This handles multiple removals cleanly without counting shifts.
  if (historySize == 0) {
    historyPosition = 0;
  } else {
    historyPosition = historySize - 1;  // default to newest
    for (size_t i = 0; i < historySize; ++i) {
      if (tempHistory[i] == currentInspirationId) {
        historyPosition = i;
        break;
      }
    }
  }

  // 6. The ID was successfully removed from history.
  return true;
}

// ============================================================================
// NVS PERSISTENCE
// ============================================================================
//
// This section handles persistent navigation state across deep sleep.
//
// It should not be responsible for persisting the actual inspiration JSON.
// That belongs in the JSON/file storage section above.
// ============================================================================

/**
 * @brief Restores the current inspiration and navigation history from NVS.
 *
 * Validates the persisted metadata and active history entries against the
 * currently loaded inspiration collection before updating the current ID and
 * history metadata. The history buffer may already be overwritten when
 * validation fails.
 *
 * @param[out] outId Receives the restored current inspiration ID on success;
 * unchanged
 * on failure.
 * @return `true` if valid state was restored, `false` otherwise.
 */
static bool loadInspirationsStateFromNvs(uint32_t& outId) {
  Preferences prefs;

  if (!prefs.begin(NVS_NS_BARDIC, true)) {
    return false;
  }

  const uint32_t magic = prefs.getUInt("m", 0);

  if (magic != NVS_MAGIC) {
    prefs.end();
    return false;
  }

  const uint32_t savedCur =
      prefs.getUInt("cur", 0);  // which inspiration was showing
  const uint16_t savedHead = prefs.getUShort("hH", 0);  // historyHead
  const uint16_t savedSize = prefs.getUShort("hS", 0);  // historySize
  const uint16_t savedPos = prefs.getUShort("hP", 0);   // // historyPosition

  const size_t expectedBytes = sizeof(history);
  const size_t gotBytes = prefs.getBytesLength("hist");

  if (gotBytes != expectedBytes) {
    prefs.end();
    return false;
  }

  const size_t readBytes = prefs.getBytes("hist", history, expectedBytes);

  prefs.end();

  if (readBytes != expectedBytes) {
    return false;
  }

  // Validate saved metadata against the current inspiration collection.
  if (inspirations.size() == 0) {
    return false;
  }

  const bool curValid = findInspirationById(savedCur) != inspirations.end();

  const bool sizeValid = (savedSize <= HISTORY_CAP);

  const bool headValid = (savedHead < HISTORY_CAP);

  const bool posValid = (savedPos <= (savedSize == 0 ? 0 : (savedSize - 1)));

  if (!curValid || !sizeValid || !headValid || !posValid) {
    return false;
  }

  // Validate every active history entry against the current inspiration
  // collection. If inspirations.json changed since last sleep, saved IDs may no
  // longer exist.

  const size_t oldest =
      wrapIndex(savedHead + HISTORY_CAP - savedSize, HISTORY_CAP);

  for (size_t i = 0; i < savedSize; i++) {
    const size_t physical = wrapIndex(oldest + i, HISTORY_CAP);

    auto it = findInspirationById(history[physical]);

    if (it == inspirations.end()) {
      return false;
    }
  }

  historyHead = savedHead;
  historySize = savedSize;
  historyPosition = savedPos;

  currentInspirationId = savedCur;
  outId = savedCur;

  return true;
}

/**
 * @brief Persist current id + history cursor to NVS before deep sleep.
 *
 * Called from main right before esp_deep_sleep_start().
 */
void inspirationsPersistForSleep() {
  Preferences prefs;

  if (!prefs.begin(NVS_NS_BARDIC, false)) {
    return;
  }

  prefs.putUInt("m", NVS_MAGIC);
  prefs.putUInt("cur", currentInspirationId);
  prefs.putUShort("hH", static_cast<uint16_t>(historyHead));
  prefs.putUShort("hS", static_cast<uint16_t>(historySize));
  prefs.putUShort("hP", static_cast<uint16_t>(historyPosition));

  prefs.putBytes("hist", history, sizeof(history));

  prefs.end();
}

// ============================================================================
// OPERATION ORCHESTRATION
// ============================================================================
//
// Random / Next / Previous operation behavior lives here.
//
// These functions coordinate deck + history + rendering but do not deal with
// HTTP or persistent JSON CRUD.
// ============================================================================

/**
 * @brief Prepare internal state for a given user action.
 *
 * Chooses what ID will be shown after the simulated work delay completes:
 * - Random always draws a new inspiration.
 * - Prev moves back within history if possible.
 * - Next moves forward within history, but draws a new inspiration if at the
 * end.
 *
 * @param action Navigation action to prepare.
 * @return `true` if the action was queued, or `false` if the action is
 * unsupported or its requested history entry cannot be selected.
 */
static bool beginWorkFor(PendingAction action) {
  operationIsNewInspiration = false;

  if (action == PendingAction::Random) {
    pendingInspirationId = drawFromDeck();
    operationIsNewInspiration = true;
    operationPhase = OperationPhase::Waiting;

    return true;
  }

  if (action == PendingAction::Prev) {
    if (historySize == 0) {
      LOG_WARN("[inspirations] Prev: no history yet.");
      return false;
    }

    if (historyPosition == 0) {
      LOG_WARN("[inspirations] Prev: already at oldest entry.");
      return false;
    }

    historyPosition--;

    if (!historyGetAtLogical(historyPosition, pendingInspirationId)) {
      LOG_ERROR("[inspirations] Prev: history read failed.");
      return false;
    }

    operationPhase = OperationPhase::Waiting;

    return true;
  }

  if (action == PendingAction::Next) {
    if (historySize == 0) {
      // No history yet; treat Next like Random.
      pendingInspirationId = drawFromDeck();
      operationIsNewInspiration = true;
      operationPhase = OperationPhase::Waiting;

      return true;
    }

    if (historyPosition < historySize - 1) {
      // Still within history; move forward.
      historyPosition++;

      if (!historyGetAtLogical(historyPosition, pendingInspirationId)) {
        LOG_ERROR("[inspirations] Next: history read failed.");
        return false;
      }

      operationPhase = OperationPhase::Waiting;

      return true;
    }

    // At newest entry; Next generates a new inspiration.
    pendingInspirationId = drawFromDeck();
    operationIsNewInspiration = true;
    operationPhase = OperationPhase::Waiting;

    return true;
  }

  return false;
}

// ============================================================================
// INITIALIZATION
// ============================================================================
//
// Boot / wake initialization belongs here.
//
// If future decks need initialization, keep the deck-specific initialization
// logic together rather than mixing it into CRUD or rendering.
// ============================================================================

/**
 * @brief Initializes the inspiration collection, deck, history, and startup
 * state.
 *
 * On cold boot, resets history. On wake from
 * sleep, restores persisted state when available or seeds history with a
 * newly drawn inspiration without rendering it.
 *
 * @param wokeFromSleep Whether to restore state from sleep persistence.
 * @return true if an inspiration is initialized, false otherwise.
 */
bool inspirationsInit(bool wokeFromSleep) {
  inspirations = readJsonFile("/inspirations.json");

  initDeck();

  if (!wokeFromSleep) {
    // Cold boot: reset history and show the splash/title.
    historyHead = 0;
    historySize = 0;
    historyPosition = 0;

    if (inspirations.size() > 0) {
      currentInspirationId = drawFromDeck();

      appendToHistory(currentInspirationId);

      return true;
    }

    return false;
  }

  // Wake from deep sleep: restore state, but don't render to avoid flash.
  uint32_t restoredId = 0;

  if (loadInspirationsStateFromNvs(restoredId)) {
    LOG_INFO("[inspirations] Wake: restored inspiration state.");

    if (deck.size() >= 2 && deck[0] == restoredId) {
      const uint32_t tmp = deck[0];
      deck[0] = deck[1];
      deck[1] = tmp;
    }

    return true;
  }

  // Fallback: no saved state; draw one and seed history so Next/Prev behave.
  if (inspirations.size() == 0) {
    return false;
  }

  historyHead = 0;
  historySize = 0;
  historyPosition = 0;

  currentInspirationId = drawFromDeck();

  appendToHistory(currentInspirationId);

  LOG_INFO("[inspirations] Wake: no saved state; seeded first inspiration.");

  return true;
}

// ============================================================================
// PUBLIC OPERATION API
// ============================================================================
//
// These are the functions main.cpp uses to tell the inspirations module to
// perform Random / Next / Previous operations.
// ============================================================================

/**
 * @brief Starts a delayed Random, Next, or Previous operation.
 *
 * Selects the pending inspiration and records the start time. The caller should
 * transition to its updating state only when this function returns `true`, then
 * call inspirationsPoll() to complete the operation.
 *
 * @param action Operation to start.
 * @param now Current time in milliseconds.
 * @return `true` if the operation was queued, or `false` if the action is
 * unsupported or its requested history entry cannot be selected.
 */
bool inspirationsStartOperation(PendingAction action, uint32_t now) {
  pendingAction = action;
  operationPhase = OperationPhase::Idle;
  operationIsNewInspiration = false;
  operationStartedAt = now;

  if (!beginWorkFor(action)) {
    pendingAction = PendingAction::None;
    operationPhase = OperationPhase::Idle;
    operationIsNewInspiration = false;

    return false;
  }

  return true;
}

/**
 * @brief Polls the pending inspiration operation and completes it when its
 * duration has elapsed.
 *
 * Selects a replacement if the pending inspiration was deleted. A completed
 * operation updates history as needed and renders the result unless no
 * inspirations remain, then resets the operation to idle.
 *
 * @param now Current time in milliseconds.
 * @return true if an operation completed during this call, false otherwise.
 */
bool inspirationsPoll(uint32_t now) {
  if (operationPhase != OperationPhase::Waiting) {
    return false;
  }

  if ((now - operationStartedAt) < OPERATION_DURATION_MS) {
    return false;
  }

  const PendingAction completedAction = pendingAction;

  // If the pending inspiration was deleted while the operation was in flight,
  // fall back to a fresh random draw so main.cpp can still transition out
  // of Updating and the display shows a valid inspiration.
  bool usedFallback = false;
  if (findInspirationById(pendingInspirationId) == inspirations.end()) {
    if (inspirations.empty()) {
      operationPhase = OperationPhase::Idle;
      pendingAction = PendingAction::None;
      operationIsNewInspiration = false;
      return true;
    }
    pendingInspirationId = drawFromDeck();
    usedFallback = true;
  }

  currentInspirationId = pendingInspirationId;

  // Maintain history semantics:
  // - Random always appends
  // - Next appends only if it generated a new inspiration
  // - Prev does not append (cursor moved within beginWork)
  // - Fallback (deleted-while-in-flight) always appends regardless of action
  if (usedFallback) {
    appendToHistory(currentInspirationId);

  } else if (completedAction == PendingAction::Random) {
    appendToHistory(currentInspirationId);

  } else if (completedAction == PendingAction::Next) {
    if (operationIsNewInspiration) {
      appendToHistory(currentInspirationId);
    }
  }

  pendingAction = PendingAction::None;
  operationPhase = OperationPhase::Idle;
  operationIsNewInspiration = false;

  return true;
}

// ============================================================================
// CURRENT INSPIRATION ACCESS
// ============================================================================
//
// Read-only information about the currently displayed inspiration.
// ============================================================================

/**
 * @brief Determines whether any inspirations are loaded.
 *
 * @return `true` if at least one inspiration is loaded, `false` otherwise.
 */
bool inspirationsHasAny() { return inspirations.size() > 0; }

/**
 * @brief Retrieves the ID of the current inspiration.
 *
 * @return uint32_t Current inspiration ID.
 */
uint32_t inspirationsGetCurrentId() { return currentInspirationId; }

/**
 * @brief Gets the text of the current inspiration.
 *
 * @return const char* The current inspiration text, or a status message when no
 * valid inspiration is selected.
 */
const char* inspirationsGetCurrentText() {
  if (inspirations.size() == 0) return "No inspirations";

  auto it = findInspirationById(currentInspirationId);

  if (it == inspirations.end()) {
    return "Invalid inspiration";
  }

  return it->text.c_str();
}

DeckEntry* inspirationsGetCurrentEntry() {
  auto it = findInspirationById(currentInspirationId);
  if (it == inspirations.end()) {
    return nullptr;
  }
  return &*it;
}

// ============================================================================
// CRUD Operations
// ============================================================================

/**
 * @brief Adds a user-sourced inspiration to the collection and persists it.
 *
 * @param text Text of the inspiration to create.
 * @return DeckEntryResult indicating whether the entry was saved successfully
 * and containing the created entry.
 */
DeckEntryResult createInspiration(std::string text) {
  // 1. Generate ID
  uint32_t id = generateNextId();

  // 2. Create Deck Entry
  DeckEntry newEntry{id, text, "user"};

  // 3. Add to in-memory vector
  inspirations.emplace_back(newEntry);

  if (saveJsonFile("/inspirations.json", inspirations)) {
    initDeck();

    // If this is the first inspiration, set it as current so the display has
    // something valid to render.
    if (inspirations.size() == 1) {
      currentInspirationId = drawFromDeck();
      appendToHistory(currentInspirationId);
    }

    // Saved successfully.
    LOG_INFO("[inspirations] createInspiration: saved successfully.");

    return {true, newEntry};

  } else {
    // Save failed.
    LOG_ERROR("[inspirations] createInspiration: save failed.");

    inspirations.pop_back();

    return {false, newEntry};
  }
}

/**
 * @brief Updates an inspiration's text and persists the collection.
 *
 * Restores the previous text when persistence fails.
 *
 * @param entryId Identifier of the inspiration to update.
 * @param text Replacement text.
 * @return A successful result containing the updated entry, or a failed result
 * whose reason distinguishes a missing entry from a persistence failure.
 */
DeckEntryResult editInspiration(uint32_t entryId, std::string text) {
  // Find existing entry.
  auto it = findInspirationById(entryId);

  if (it == inspirations.end()) {
    return {false, std::nullopt, EntryFailReason::NotFound};
  }

  std::string oldText = it->text;

  // Update existing text.
  it->text = text;

  if (saveJsonFile("/inspirations.json", inspirations)) {
    // Saved successfully.
    LOG_INFO("[inspirations] editInspiration: saved successfully.");

    return {true, *it};

  } else {
    // Save failed.
    LOG_ERROR("[inspirations] editInspiration: save failed.");

    // Roll back the in-memory change.
    it->text = oldText;

    return {false, std::nullopt, EntryFailReason::PersistenceFailed};
  }
}

// ============================================================================
// CRUD — DELETE
// ============================================================================

/**
 * @brief Deletes an inspiration and persists the remaining collection.
 *
 * After persistence succeeds, removes the identifier from the shuffled deck
 * and navigation history. Deleting the current inspiration selects a
 * replacement or clears the current identifier when the collection becomes
 * empty. A persistence failure restores the removed in-memory entry.
 *
 * @param entryId Identifier of the inspiration to delete.
 * @return A result indicating success, a missing entry, or a persistence
 * failure.
 */
DeleteDeckEntryResult deleteInspiration(uint32_t entryId) {
  bool isCurrentInspiration = false;

  // Find the existing entry by its persistent ID.
  auto it = findInspirationById(entryId);

  // The entry does not exist, so there is nothing to delete.
  if (it == inspirations.end()) {
    return {false, DeleteFailReason::NotFound};
  }

  if (it->id == currentInspirationId) {
    isCurrentInspiration = true;
  }

  // Save a copy of the entry and its position so the in-memory
  // change can be rolled back if saving to the JSON file fails.
  DeckEntry oldEntry = *it;
  size_t oldPosition = std::distance(inspirations.begin(), it);

  // Remove the entry from the collection of inspirations.
  // This does not automatically remove its ID from the deck or history.
  inspirations.erase(it);

  // Persist the updated collection to the JSON file.
  if (saveJsonFile("/inspirations.json", inspirations)) {
    LOG_INFO("[inspirations] deleteInspiration: saved successfully.");

    // Remove the deleted ID from the shuffled deck.
    auto deckIt = std::find(deck.begin(), deck.end(), entryId);

    if (deckIt != deck.end()) {
      // Get the deleted ID's position in the deck.
      size_t deckIndex = std::distance(deck.begin(), deckIt);

      // If the deleted ID was before the next-to-draw position,
      // the next-to-draw position shifts backward by one.
      if (deckIndex < deckPosition) {
        deckPosition--;
      }

      // Remove the ID from the deck.
      deck.erase(deckIt);
    }

    // Remove the deleted ID from navigation history.
    removeFromHistory(entryId);

    // render a new inspiration.
    if (isCurrentInspiration) {
      if (inspirations.size() == 0) {
        currentInspirationId = 0;
      } else {
        currentInspirationId = drawFromDeck();
        appendToHistory(currentInspirationId);
      }
    }
    return {true};
  }

  // Saving failed, so restore the deleted entry in memory.
  LOG_ERROR("[inspirations] deleteInspiration: save failed.");

  inspirations.insert(inspirations.begin() + oldPosition, oldEntry);

  return {false, DeleteFailReason::PersistenceFailed};
}
