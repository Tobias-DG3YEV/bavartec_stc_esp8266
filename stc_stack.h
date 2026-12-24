// The curve arithmetic of the key agreement needs about 2.7 KB of stack, and the
// sketch has 4 KB in total, part of which the web server is already using. The core
// keeps a second, 6 KB stack for BearSSL (allocated by the WiFiClientSecure object
// in cert.ino); agree() runs on that one. Include this file exactly once.

#ifndef STC_STACK_H
#define STC_STACK_H

#include "stc_auth.h"

struct AgreeJob {
  uint8_t *priv;
  const uint8_t *appPub;
  uint8_t *devPub;
  uint8_t *key;
  uint8_t *confirm;
  bool ok;
};

extern "C" void stc_agree(AgreeJob *job) {
  job->ok = stc::agree(job->priv, job->appPub, job->devPub, job->key, job->confirm);
}

#ifdef __XTENSA__
  #include <StackThunk.h>
extern "C" void thunk_stc_agree(AgreeJob *job);
make_stack_thunk(stc_agree);
#else
  #define thunk_stc_agree stc_agree
#endif

#endif
