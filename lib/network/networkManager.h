#ifndef NETWORK_MANAGER_H
#define NETWORK_MANAGER_H

#include <cstdint>

static constexpr const char* BARDS_HOSTNAME = "bardsassistant";

/** Result of entering web mode: covers WiFi.begin() and MDNS.begin() outcomes.
 */
enum class WebModeResult : uint8_t { SUCCESS, CONNECTION_FAILED, MDNS_FAILED };

/** Result of polling the WebMode configuration process. */
enum class WebModePollResult : uint8_t { IN_PROGRESS, SUCCESS, FAILED };

/** Result of starting the WebMode configuration process. */
enum class WebModeStartResult : uint8_t { STARTED, START_FAILED, NO_CREDENTIALS };

enum class MDNSResult : uint8_t { SUCCESS, MDNS_FAILED };

/** Result of polling the Wi-Fi configuration process. */
enum class WiFiConfigurationPollResult : uint8_t {
  IN_PROGRESS,
  SUCCESS,
  FAILED,
  CANCELLED
};

/** Result of starting the Wi-Fi configuration process. */
enum class WiFiConfigurationStartResult : uint8_t {
  STARTED,
  ALREADY_ACTIVE,
  START_FAILED
};

/**
 * @brief Disconnects from the current Wi-Fi network and powers down the radio.
 *
 * Credentials are preserved so startWebModeConnection() can reconnect.
 */
void disconnectWiFi();

/**
 * @brief Connects using saved credentials and starts mDNS.
 *
 * @return WebModeResult::SUCCESS if Wi-Fi has an IP address and mDNS starts,
 * CONNECTION_FAILED if Wi-Fi is disconnected or has no IP address after the
 * timeout, or MDNS_FAILED if mDNS fails.
 */
WebModeResult enterWebMode();

/**
 * @brief Starts mDNS for an existing Wi-Fi connection without reconnecting.
 *
 * Used after a successful provisioning where WiFiManager already holds a live
 * connection. Skips WiFi.begin() to avoid dropping the IP before mDNS starts.
 *
 * @return WebModeResult::SUCCESS if mDNS starts, MDNS_FAILED if it does not.
 */
WebModeResult enterWebModeAlreadyConnected();

/**
 * @brief Starts mDNS for the current Wi-Fi connection.
 *
 * @return MDNSResult::SUCCESS if mDNS starts, MDNS_FAILED if it does not.
 */
MDNSResult startMDNS();

/**
 * @brief Stops mDNS and disconnects Wi-Fi, returning to offline mode.
 *
 * Callers must stop WebServerManager before calling this.
 */
void exitWebMode();

// For provisioning.

/**
 * @brief Determines whether at least one known Wi-Fi network is configured.
 *
 * @return true if the credential store reports a nonzero valid count, false
 * if it is empty, cannot be opened, or has an invalid count. Individual
 * credentials are not checked.
 */
bool hasKnownNetwork();

/**
 * @brief Starts the WiFiManager configuration portal in non-blocking mode.
 *
 * The configuration process continues to be serviced by
 * pollWiFiConfiguration() while the main application loop continues running.
 * Submitted credentials are offered to the credential store before the
 * connection outcome is known; storage failures do not abort provisioning or
 * change its reported result. The portal timeout is 180 seconds.
 *
 * @return WiFiConfigurationStartResult::STARTED if configuration started,
 *         ALREADY_ACTIVE if configuration is already running, or
 *         START_FAILED if configuration could not be started.
 */
WiFiConfigurationStartResult startWiFiConfiguration();

/**
 * @brief Polls the active WiFiManager configuration process.
 *
 * This function should be called repeatedly from the main application loop
 * while Wi-Fi configuration is active.
 *
 * @return WiFiConfigurationPollResult::IN_PROGRESS while configuration is
 *         still running, SUCCESS when configuration completes successfully,
 *         FAILED after a timeout or unsuccessful credential submission, or
 *         CANCELLED when the portal closes without a submission.
 */
WiFiConfigurationPollResult pollWiFiConfiguration();

/**
 * @brief Attempts a Wi-Fi connection using the credential store's networks.
 *
 * Enables station mode and runs WiFiMulti with a 5,000-millisecond connection
 * timeout. Call pollWebModeConnection() after STARTED to check the outcome;
 * STARTED does not guarantee a connection. Each STARTED result resets the
 * polling timeout to now. Does not start mDNS or the web server.
 *
 * @param now Current uptime in milliseconds, used as the timeout's start time.
 * @return WebModeStartResult::NO_CREDENTIALS if the count is unavailable or
 * zero,
 * START_FAILED if a credential cannot be read or WiFiMulti reports
 * WL_CONNECT_FAILED, or STARTED otherwise. Failure does not disconnect Wi-Fi.
 */
WebModeStartResult startWebModeConnection(uint32_t now);

/**
 * @brief Checks a connection attempt started by startWebModeConnection().
 *
 * Call repeatedly after STARTED. Success takes precedence over the timeout,
 * including at or after 5,000 milliseconds. Failure does not disconnect Wi-Fi;
 * callers must handle cleanup.
 *
 * @param now Current uptime in milliseconds, on the same clock as the start.
 * @return WebModePollResult::SUCCESS when connected with a nonzero local IP,
 * FAILED if 5,000 milliseconds have elapsed or Wi-Fi reports WL_CONNECT_FAILED
 * or WL_NO_SSID_AVAIL, or IN_PROGRESS otherwise.
 */
WebModePollResult pollWebModeConnection(uint32_t now);

/**
 * @brief Disconnects Wi-Fi, powers down the radio, and clears saved settings.
 */
void resetWiFiSettings();

#endif
