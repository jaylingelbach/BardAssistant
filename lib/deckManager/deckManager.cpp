#include "deckManager.h"

#include <Preferences.h>

#include <cstdint>

#include "inspiration.h"
#include "insults.h"
#include "log.h"
#include "persist_keys.h"

DeckId activeDeck;

bool deckInitialized[static_cast<size_t>(DeckId::_Count)] = {};

// sets up state.
// passes wokeFromSleep down to whichever deck module it's initializing.
DeckInitResult deckManagerInit(DeckId deckId, bool wokeFromSleep) {
  activeDeck = deckId;
  switch (deckId) {
    case DeckId::Insults:
      if (insultsInit(wokeFromSleep)) {
        deckInitialized[static_cast<size_t>(deckId)] = true;
        return DeckInitResult::Initialized;
      }
      return DeckInitResult::Failure;
    case DeckId::Bardic:
      if (inspirationsInit(wokeFromSleep)) {
        deckInitialized[static_cast<size_t>(deckId)] = true;
        return DeckInitResult::Initialized;
      }
      return DeckInitResult::Failure;
  }
  return DeckInitResult::Failure;
}

bool deckManagerHasAny() {
  switch (activeDeck) {
    case DeckId::Bardic:
      return inspirationsHasAny();

    case DeckId::Insults:
      return insultsHasAny();
  }
  return false;
}

const DeckEntry* deckManagerGetCurrentEntry() {
  switch (activeDeck) {
    case DeckId::Bardic:
      return inspirationsGetCurrentEntry();

    case DeckId::Insults:
      return insultsGetCurrentEntry();
  }
  return nullptr;
}

void deckManagerPersistForSleep() {
  switch (activeDeck) {
    case DeckId::Bardic:
      inspirationsPersistForSleep();
      break;
    case DeckId::Insults:
      insultsPersistForSleep();
      break;
  }
}

bool deckManagerStartOperation(PendingAction action, uint32_t now) {
  switch (activeDeck) {
    case DeckId::Bardic:
      return inspirationsStartOperation(action, now);
    case DeckId::Insults:
      return insultsStartOperation(action, now);
  }
  return false;
}

bool deckManagerPoll(uint32_t now) {
  switch (activeDeck) {
    case DeckId::Bardic:
      return inspirationsPoll(now);
    case DeckId::Insults:
      return insultsPoll(now);
  }
  return false;
}
static DeckSetActiveResult persistActiveDeck(DeckId deckId) {
  Preferences prefs;
  if (!prefs.begin(NVS_NS, false)) {
    return DeckSetActiveResult::PersistenceFailed;
  }
  const bool wrote =
      prefs.putUChar(NVS_KEY_ACTIVE_DECK, static_cast<uint8_t>(deckId)) > 0;
  prefs.end();
  return wrote ? DeckSetActiveResult::Success
               : DeckSetActiveResult::PersistenceFailed;
}

// Already-initialized decks skip re-init but still persist — the active deck may have changed since last switch.
// Mid-session init always passes wokeFromSleep=false regardless of actual wake state.
DeckSetActiveResult deckManagerSetActive(DeckId deckId) {
  if (deckId == activeDeck) {
    return DeckSetActiveResult::AlreadyActive;
  } else if (deckInitialized[static_cast<size_t>(deckId)] == true) {
    activeDeck = deckId;
    return persistActiveDeck(deckId);
  } else {
    bool initOk = false;
    switch (deckId) {
      case DeckId::Insults:
        initOk = insultsInit(false);
        break;
      case DeckId::Bardic:
        initOk = inspirationsInit(false);
        break;
    }
    if (!initOk) return DeckSetActiveResult::Failure;
    activeDeck = deckId;
    deckInitialized[static_cast<size_t>(deckId)] = true;
    return persistActiveDeck(deckId);
  }
}