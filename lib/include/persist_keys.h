#ifndef PERSIST_KEYS_H
#define PERSIST_KEYS_H

// Shared NVS namespace used by BOTH:
// - main.cpp (wake detection via "slept")
// - insults.cpp (persist/restore insult state)
#define NVS_NS "bards"

// Bardic inspiration deck (inspiration.cpp)
#define NVS_NS_BARDIC "bardic"

// Credential store (credentialStore.cpp)
#define NVS_NS_CREDS "bards_creds"
#define NVS_KEY_COUNT "cnt"
#define NVS_KEY_SSID "ssid"  // appended with index: ssid0, ssid1, ...
#define NVS_KEY_PASS "pass"  // appended with index: pass0, pass1, ...

// Sleep after period of activity
#define NVS_KEY_SLEEP_MS "sleep_after_ms"

// Last active deck (stored as uint8_t matching DeckId enum)
#define NVS_KEY_ACTIVE_DECK "active_deck"

#endif  // PERSIST_KEYS_H
