#include "deckManager.h"

#include <cstdint>

#include "inspiration.h"
#include "insults.h"
#include "log.h"

DeckId activeDeck;

// sets up state.
// passes wokeFromSleep down to whichever deck module it's initializing.
DeckInitResult deckManagerInit(DeckId deckId, bool wokeFromSleep) {
  activeDeck = deckId;

  switch (deckId) {
    case DeckId::Insults:
      return insultsInit(wokeFromSleep) ? DeckInitResult::Initialized
                                        : DeckInitResult::Failure;

    case DeckId::Bardic:
      return inspirationsInit(wokeFromSleep) ? DeckInitResult::Initialized
                                             : DeckInitResult::Failure;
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

// insultsInit(wokeFromSleep)	deckManagerInit(DeckId::Insults, wokeFromSleep)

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