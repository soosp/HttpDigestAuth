#pragma once

#include "Arduino.h"
#if defined(ARDUINO_ARCH_ESP32) || defined(ARDUINO_ARCH_ESP8266)
  // Use native MD5 implementation
  #include <MD5Builder.h>
  // Use NVS as persistent storage (native on ESP32, shymanskyy/Preferences
  // on ESP8266)
  #include <Preferences.h>
  using Prefs = Preferences;
  #if defined(ARDUINO_ARCH_ESP32)
    #include <nvs.h>   // _beginRead asks NVS itself whether a namespace exists
  #endif
#elif defined(ARDUINO_ARCH_AVR)
  // Use akkoyun/MD5 implementation
  #include <MD5.h>
  // Use EEPROM as persistent storage
  #include <EEPROMPreferences.h>
  using Prefs = EEPROMPreferences;
#else
// TODO: provide platform-specific MD5, mutex and configuration saver
//       implementation
#endif

/**
 * @brief Thread-safe helper class for HTTP Digest Authentication.
 *
 * Stores the username, realm, password and the corresponding MD5 hash
 * in the format required by HTTP Digest Auth: md5("user:realm:password")
 *
 * Example:
 *   user: "admin", realm: "local", password: "admin"
 *   hash: md5("admin:local:admin") = "44880d12b5ed7d15aa3c2ffbb413b15c"
 *
 * All setter methods are protected by a mutex and safe to call from multiple tasks.
 * Getter methods return a copy into a caller-provided buffer to avoid data races.
 *
 * Platform support:
 *   - ESP32 (FreeRTOS): uses SemaphoreHandle_t
 *   - ESP8266 and AVR: single-threaded, no mutex is needed
 */
class HttpDigestAuth {
  class Helpers {
    public:
      /**
       * @brief A helper template for replacing `std::max` for compatibility with
       *        the AVR platform
       */
      template <typename T>
      static constexpr T _max3(T a, T b, T c) {
        return (a > b) ? ((a > c) ? a : c) : ((b > c) ? b : c);
      }
  };

public:
  // Maximum lengths for authentication fields (without null terminator).
  // Each length is overridable via a preprocessor macro (see README).
#ifndef HTTP_DIGEST_AUTH_MAX_USER_LEN
  static constexpr size_t   MAX_USER_LEN      = 16;
#else
  static constexpr size_t   MAX_USER_LEN      = HTTP_DIGEST_AUTH_MAX_USER_LEN;
#endif
  static constexpr size_t   MAX_USER_SIZE     = MAX_USER_LEN + 1;

#ifndef HTTP_DIGEST_AUTH_MAX_PASSWORD_LEN
  static constexpr size_t   MAX_PASSWORD_LEN  = 64;
#else
  static constexpr size_t   MAX_PASSWORD_LEN  = HTTP_DIGEST_AUTH_MAX_PASSWORD_LEN;
#endif
  static constexpr size_t   MAX_PASSWORD_SIZE = MAX_PASSWORD_LEN + 1;

#ifndef HTTP_DIGEST_AUTH_MAX_REALM_LEN
  static constexpr size_t   MAX_REALM_LEN     = 64;
#else
  static constexpr size_t   MAX_REALM_LEN     = HTTP_DIGEST_AUTH_MAX_REALM_LEN;
#endif
  static constexpr size_t   MAX_REALM_SIZE    = MAX_REALM_LEN + 1;

#ifndef HTTP_DIGEST_AUTH_MUTEX_TIMEOUT
  static constexpr uint32_t MUTEX_TIMEOUT     = 1000;
#else 
  static constexpr uint32_t MUTEX_TIMEOUT     = HTTP_DIGEST_AUTH_MUTEX_TIMEOUT;
#endif

  static constexpr size_t   MD5_HASH_LEN      = 32;
  static constexpr size_t   MD5_HASH_SIZE     = MD5_HASH_LEN + 1;

  // JSON length is computed from the field lengths plus the structural
  // overhead of the JSON output, with some reserve. Not user-configurable.
  // Format: {"user":"...","realm":"...","md5":"..."}
  //   fixed structural characters: 31, reserve: JSON_RESERVE
  static constexpr size_t   JSON_RESERVE      = 16;
  static constexpr size_t   JSON_LEN          = MAX_USER_LEN + MAX_REALM_LEN
                                                + MD5_HASH_LEN + 31 + JSON_RESERVE;
  static constexpr size_t   JSON_SIZE         = JSON_LEN + 1;

  /**
   * @brief Default constructor. Initializes with admin/local/admin credentials.
   */
  explicit HttpDigestAuth() : HttpDigestAuth("admin", "local", "admin") {}

  /**
   * @brief Constructor with custom credentials.
   * @param user   Username
   * @param realm  Authentication realm
   * @param pw     Password
   */
  explicit HttpDigestAuth(const char* user, const char* realm, const char* pw) {
#ifdef ARDUINO_ARCH_ESP32
    _mutex = xSemaphoreCreateMutex();
#endif
    setCredentials(user, realm, pw);
  }

  /**
   * @brief Structure to use the credential data in your code
   *        as a single datatype.
   * @details See setCredentials and getCredentials for further usage
   *          information.
   */
  struct Credentials {
    char user[MAX_USER_SIZE];
    char realm[MAX_REALM_SIZE];
    char pw[MAX_PASSWORD_SIZE];
    char md5[MD5_HASH_SIZE];
  };

  /** @brief Sets the password and updates the MD5 hash. */
  bool setPassword(const char* pw) {
    if (!_lock()) return false;
    snprintf(_pw, MAX_PASSWORD_SIZE, "%s", pw);
    _md5Hash(_md5, _user, _realm, _pw);
    _unlock();
    return true;
  }

  /** @brief Sets the username and password, then updates the MD5 hash. */
  bool setUserAndPassword(const char* user, const char* pw) {
    if (!_lock()) return false;
    snprintf(_user, MAX_USER_SIZE, "%s", user);
    snprintf(_pw, MAX_PASSWORD_SIZE, "%s", pw);
    _md5Hash(_md5, _user, _realm, _pw);
    _unlock();
    return true;
  }

  /**
   * @brief Sets all credential data and updates the MD5 hash.
   * @param user   Username
   * @param realm  Authentication realm
   * @param pw     Password
   * @return true if the mutex was acquired, false on timeout
   */
  bool setCredentials(const char* user, const char* realm, const char* pw) {
    if (!_lock()) return false;
    snprintf(_user, MAX_USER_SIZE, "%s", user);
    snprintf(_realm, MAX_REALM_SIZE, "%s", realm);
    snprintf(_pw, MAX_PASSWORD_SIZE, "%s", pw);
    _md5Hash(_md5, _user, _realm, _pw);
    _unlock();
    return true;
  }

  /**
   * @brief Sets all credential data and updates the MD5 hash.
   * @param cred Credentials structure
   * @return true if the mutex was acquired, false on timeout
   * @details It does neither use md5 field as input nor updates it.
   *          The internal MD5 hash is calculated from the other credentials.
   */
  bool setCredentials(const Credentials cred) {
    if (!_lock()) return false;
    snprintf(_user, MAX_USER_SIZE, "%s", cred.user);
    snprintf(_realm, MAX_REALM_SIZE, "%s", cred.realm);
    snprintf(_pw, MAX_PASSWORD_SIZE, "%s", cred.pw);
    _md5Hash(_md5, _user, _realm, _pw);
    _unlock();
    return true;
  }


  /**
   * @brief Copies the username into the caller-provided buffer.
   * @param buf  Destination buffer
   * @param len  Size of destination buffer
   * @return true if the mutex was acquired, false on timeout
   */
  bool getUser(char* buf, size_t len) const {
    if (!_lock()) return false;
    snprintf(buf, len, "%s", _user);
    _unlock();
    return true;
  }

  /**
   * @brief Copies the MD5 hash into the caller-provided buffer.
   *        The hash is in the format: md5("user:realm:password")
   * @param buf  Destination buffer (should be at least MD5_HASH_SIZE bytes)
   * @param len  Size of destination buffer
   * @return true if the mutex was acquired, false on timeout
   */
  bool getHash(char* buf, size_t len) const {
    if (!_lock()) return false;
    snprintf(buf, len, "%s", _md5);
    _unlock();
    return true;
  }

  /**
   * @brief Copies the Realm into the caller-provided buffer.
   * @param buf  Destination buffer (should be at least MAX_REALM_SIZE bytes)
   * @param len  Size of destination buffer
   * @return true if the mutex was acquired, false on timeout
   */
  bool getRealm(char* buf, size_t len) const {
    if (!_lock()) return false;
    snprintf(buf, len, "%s", _realm);
    _unlock();
    return true;
  }

  /**
   * @brief Gets authentication fields.
   * @param creds  Credentials structure
   * @return true if the mutex was acquired, false on timeout
   * @details It does not get pw (password) field. It used as input
   *          in setCredentials only.
   */
  bool getCredentials(Credentials& creds) const {
    if (!_lock()) return false;
    snprintf(creds.user,  MAX_USER_SIZE,  "%s", _user);
    snprintf(creds.realm, MAX_REALM_SIZE, "%s", _realm);
    snprintf(creds.md5,   MD5_HASH_SIZE,  "%s", _md5);
    _unlock();
    return true;
  }

  /**
   * @brief Converts auth data (user, realm and md5 hash) to JSON text.
   * @param json Destination buffer for JSON text.
   * @param len  Size of destination buffer
   * @return true if the mutex was acquired,
   *         false on timeout, or output truncated
   */
  bool toJson(char *json, size_t len) const {
    constexpr uint16_t bs = Helpers::_max3(MAX_USER_SIZE, MAX_REALM_SIZE, MD5_HASH_SIZE) + 64;
    char buffer[bs];
    bool ok = true;

    // JSON starts
    json[0] = '\0';
    ok = ok && _strncatJson(json, "{", len);
    // Start using private variables
    if (!_lock()) return false;
    // Username
    snprintf(buffer, bs, "\"user\":\"%s\",", _user);
    ok = ok && _strncatJson(json, buffer, len);
    // Realm
    snprintf(buffer, bs, "\"realm\":\"%s\",", _realm);
    ok = ok && _strncatJson(json, buffer, len);
    // MD5
    snprintf(buffer, bs, "\"md5\":\"%s\"", _md5);
    // End of using private variables
    _unlock();
    ok = ok && _strncatJson(json, buffer, len);
    // JSON ends
    ok = ok && _strncatJson(json, "}", len);
    return ok;
  }

  /**
   * @brief Saves all authentication fields and the MD5 hash to the flash.
   * @param  ns The namesapace to save.
   * @return true on success, false otherwise
   */
  bool save(const char* ns = "auth") {
    if (!_lock()) return false;
    Prefs p;
    bool ok = p.begin(ns, _RW_MODE);
    if (ok) {
      ok = (p.putString("user", _user) > 0)       && ok;
      ok = (p.putString("realm", _realm) > 0)     && ok;
      ok = (p.putString("md5", _md5) > 0)         && ok;
      ok = (p.putBool("isInitialized", true) > 0) && ok;
      p.end();
    }
    _unlock();
    return ok;
  }

  /**
   * @brief Restores all authentication fields and the MD5 hash from the flash.
   * @param  ns The namespace from which to restore.
   * @return true on success, false otherwise
   */
  bool restore(const char* ns = "auth") {
    if (!_lock()) return false;
    Prefs p;
    bool ok = _beginRead(p, ns);
    if (ok) {
      // Load already saved data
      ok = p.isKey("isInitialized");
      if (ok) {
        p.getString("user", _user, MAX_USER_SIZE);
        p.getString("realm", _realm, MAX_REALM_SIZE);
        p.getString("md5", _md5, MD5_HASH_SIZE);
      }
      p.end();
    }
    _unlock();
    return ok;
  }

  /**
   * @brief Clears all saved authentication data from the flash.
   * @param  ns The namespace to clear.
   * @return true on success, false otherwise
   */  
  bool clear(const char* ns = "auth") {
    if (!_lock()) return false;
    Prefs p;
    bool ok = (p.begin(ns, _RW_MODE));
    if (ok) {
      p.clear();
      p.end();
    }
    _unlock();
    return ok;
  }


private:
#ifdef ARDUINO_ARCH_ESP32
  mutable SemaphoreHandle_t _mutex;
#endif

  char _user [MAX_USER_SIZE];
  char _realm[MAX_REALM_SIZE];
  char _md5  [MD5_HASH_SIZE];
  char _pw   [MAX_PASSWORD_SIZE];

#ifdef ARDUINO_ARCH_ESP32
  /** @brief Tries to acquire the mutex. @return true on success, false on timeout. */
  bool _lock(uint32_t timeoutMs = MUTEX_TIMEOUT) const {
    return xSemaphoreTake(_mutex, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
  }
#elif defined(ARDUINO_ARCH_ESP8266) || defined(ARDUINO_ARCH_AVR)
  /** @brief No-op on ESP8266 and AVR. @return true. */
  bool _lock(uint32_t /*timeoutMs*/ = MUTEX_TIMEOUT) const {
    return true;
  }
#endif

  /** @brief Releases the mutex. */
  void _unlock() const {
#ifdef ARDUINO_ARCH_ESP32
    xSemaphoreGive(_mutex);
#endif
  }

  /**
   * @brief Computes md5("user:realm:pw") and stores the result in md5.
   *        This is the format required by HTTP Digest Authentication (RFC 7616).
   */
  void _md5Hash(char* md5, const char* user, const char* realm, const char* pw) {
    constexpr size_t l = (MAX_USER_SIZE) + (MAX_REALM_SIZE) + (MAX_PASSWORD_SIZE);
    char s[l];
    snprintf(s, l, "%s:%s:%s", user, realm, pw);
    _md5Calc(s, md5);
  }

  /** @brief Computes the MD5 hash of str and stores it as a hex string in md5. */
  void _md5Calc(const char* str, char md5[MD5_HASH_SIZE]) {
#if defined(ARDUINO_ARCH_ESP32) || defined(ARDUINO_ARCH_ESP8266)
    MD5Builder builder;
    builder.begin();
    builder.add(str);
    builder.calculate();
    builder.getChars(md5);
#elif defined(ARDUINO_ARCH_AVR)
    uint8_t hash[16];
    MD5::Hash(str, hash);    // one-shot, stack-only, 0 heap
    MD5::Digest(hash, md5);  // hash[16] -> hex string[33]
#endif
  }
  /**
   * @brief Append @p buffer to @p json without exceeding @p jsonLen bytes.
   *
   * @param json     Destination JSON string (null-terminated).
   * @param buffer   String to append.
   * @param jsonLen  Total capacity of @p json in bytes.
   * @return  @c true  — buffer written to JSON successfully
   *          @c false — output truncated
   */
  static inline bool _strncatJson(char* json, const char* buffer, size_t jsonLen) {
      size_t remaining = (strlen(json) < jsonLen)
                        ? (jsonLen - strlen(json) - 1)
                        : 0;
      if (remaining == 0) return false;
      size_t toAppend = strlen(buffer);
      strncat(json, buffer, remaining);
      return toAppend <= remaining;  // false if truncated
  }

  /** @brief Read-write mode for Preferences library */
  const bool _RW_MODE = false;

  /** @brief Read-only mode for Preferences library */
  const bool _RO_MODE = true;

  /**
   * @brief Opens @p ns for reading; false, quietly, when nothing was ever
   *        saved there.
   *
   * A namespace that does not exist yet is what restore() finds on a device
   * that has never saved its credentials — a normal state. The ESP32 core's
   * Preferences::begin() logs it at error level all the same ("nvs_open
   * failed: NOT_FOUND"), so nvs_open() is asked first: the same answer,
   * without the line. Only NOT_FOUND is answered here; any other failure is
   * left to begin(), which reports it. On ESP8266 and AVR the call goes
   * straight through.
   */
  bool _beginRead(Prefs& p, const char* ns) {
#if defined(ARDUINO_ARCH_ESP32)
    nvs_handle_t h;
    const esp_err_t err = nvs_open(ns, NVS_READONLY, &h);
    if (err == ESP_OK) {
      nvs_close(h);
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
      log_d("%s: nothing saved yet, nothing to restore", ns);
      return false;
    }
#endif
    return p.begin(ns, _RO_MODE);
  }
};