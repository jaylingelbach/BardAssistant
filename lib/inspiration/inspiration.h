#ifndef INSPIRATION_H
#define INSPIRATION_H

#include <string>
#include <vector>

#include "deckTypes.h"

bool inspirationsInit(bool wokeFromSleep);

bool inspirationsHasAny();

DeckEntry* inspirationsGetCurrentEntry();

bool inspirationsStartOperation(PendingAction action, uint32_t now);

bool inspirationsPoll(uint32_t now);

void inspirationsPersistForSleep();

const char* inspirationsGetCurrentText();

uint32_t inspirationsGetCurrentId();

const std::vector<DeckEntry>& inspirationsGetAll();

DeckEntryResult createInspiration(std::string text);

DeckEntryResult editInspiration(uint32_t entryId, std::string text);

DeleteDeckEntryResult deleteInspiration(uint32_t entryId);

#endif  // INSPIRATION_H