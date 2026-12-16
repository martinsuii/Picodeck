// ****************************************************************************
//
//                  PicoDeck — credential manager
//
//   Generates the one-time token used to register a developer account at
//   pico.msuii.dev. Only reachable while /Conf/credman.txt exists .
//
//   The token is 32 hex digits (an 8-byte random nonce plus a keyed
//   HMAC-SHA256 tag), shown in four groups and as a QR that opens the
//   registration form with the token filled in. It is stored in
//   /Conf/cred.txt so it survives a reboot. The server verifies the tag
//   before accepting it and records the token so it can only be used once.
//
//   This is a soft gate, not a secret: anyone who can read the SD card or
//   the firmware image can forge tokens. The server still reviews every
//   package before publishing.
//
// ****************************************************************************

#ifndef _CRED_APP_H
#define _CRED_APP_H

#include "../include.h"

#ifdef __cplusplus
extern "C" {
#endif

// Settings > Credential manager (shown while /Conf/credman.txt exists).
void CredentialRun(void);

#ifdef __cplusplus
}
#endif

#endif // _CRED_APP_H
