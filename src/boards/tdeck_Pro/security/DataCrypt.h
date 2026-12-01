#pragma once
// Encryption of what the radio stores (Settings > Storage > Encrypt stored data): off unless the
// owner switches it on, needs a lock password.
//
//  * The LittleFS partition (messages, contacts, identities, name cache): AES-256-XTS in units of
//    128 bytes, put under the file system with the linker's --wrap on esp_partition_read / write
//    (platformio.ini). Free space is encrypted too.
//  * Private settings in NVS (blobs and strings of the namespaces in kSealedNs): AES-256-GCM per
//    value, with --wrap on nvs_get / nvs_set. Other settings (screen, power, battery) stay plain.
//
// The key is random, sealed with the password in the vault's record (SecretVault). After a start
// the radio asks for the password before it opens its storage, so until then it neither receives
// nor sends. While it runs, also with the screen locked, the key is in RAM: someone with the running
// radio and the tools could read it out over the chip's debug port. Switched off, what is in the
// flash is of no use without the password. Not covered: the SD card, the map and battery settings.
//
// Switching on or off converts the partition in place at the next start (about 3 minutes). Each
// 32 KB piece is first copied to the end of the spare app slot, so a power cut does no harm.
#include <stddef.h>
#include <stdint.h>

namespace datacrypt {

#if defined(SIMULATOR)
inline bool supported() { return false; }
inline void boot(uint8_t) {}
inline void setKey(const uint8_t*) {}
inline bool convert(bool, void (*)(int)) { return false; }
inline void convertDone() {}
inline bool convertSettings(bool) { return false; }
#else
bool supported();
// Before anything opens the settings: state = vault::encState(). While it is not ENC_OFF and
// there is no key yet, private settings read as missing and cannot be written.
void boot(uint8_t state);
void setKey(const uint8_t* key);                 // 64 bytes, nullptr = off. From now on the partition is read and written through it
// The whole partition, with the key set, before it is mounted. Carries on where a power cut
// stopped it. progress(percent).
bool convert(bool encrypt, void (*progress)(int));
void convertDone();                              // the vault has the new state: the notes can go
// Every private setting once more: sealed if the key is set, plain after setKey(nullptr).
bool convertSettings(bool toSealed);
#endif

}  // namespace datacrypt
