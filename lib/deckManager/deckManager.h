#ifndef DECK_MANAGER_H
#define DECK_MANAGER_H

#include <cstdint>

#include "deckTypes.h"

enum class DeckId : uint8_t { Insults, Bardic };

enum class DeckInitResult : uint8_t { Initialized, Failure };

DeckInitResult deckManagerInit(DeckId deckId, bool wokeFromSleep);

void deckManagerSetActive(DeckId deckId);

DeckId deckManagerGetActiveDeck();

bool deckManagerHasAny();

const DeckEntry* deckManagerGetCurrentEntry();

bool deckManagerStartOperation(PendingAction, uint32_t now);

bool deckManagerPoll(uint32_t now);

void deckManagerPersistForSleep();

#endif  // DECK_MANAGER_H