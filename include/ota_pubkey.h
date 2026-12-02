// ============================================================
//  ota_pubkey.h  —  public key for checking firmware update signatures (ECDSA P-256)
//
//  The matching private key never goes to git. scripts/release.sh signs with it
//  (default ~/.config/esp32-s3-rtpmidi-to-usb/ota_signing_key.pem, or $OTA_SIGNING_KEY)
//  and refuses to sign when it does not match this public key.
//  Changing the key: firmware with the new key must first be installed by cable
//  (or signed with the old key) – an update signed with an unknown key is rejected.
// ============================================================
#pragma once

static const char OTA_PUBKEY_PEM[] =
  "-----BEGIN PUBLIC KEY-----\n"
  "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE5QprSKCfLb4n/Yp3QrTuPI6W7dst\n"
  "Tw7jdW+04QQlrt1ukVwJBqytl2hZV6T4aWZAOfPEcl88mK4s8CtAN+Fr9w==\n"
  "-----END PUBLIC KEY-----\n";
