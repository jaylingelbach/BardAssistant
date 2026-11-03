#include <cstdint>
enum class DeckId : uint8_t { Insults, Bardic };

// init
// setActiveDeck
// getActiveDeck
// hasAny
// deckMangagerGetCurrentEntry
const DeckEntry* deckManagerGetCurrentEntry();
// deckManagerStartOperation
// deckManagerPoll should tell main.cpp when the operation completes, just as
// insultsPoll() does today. persistForSleep
