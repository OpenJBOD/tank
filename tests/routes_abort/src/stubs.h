/* Fakes behind the two real route handlers and the real auth.c. */
#ifndef ROUTES_ABORT_STUBS_H_
#define ROUTES_ABORT_STUBS_H_

#include <stdbool.h>
#include <stdint.h>

#include "settings.h"

/* The sessions the fake store accepts: alice's, until it ends, and the admin's. */
#define VICTIM_COOKIE "session=victim"
#define ADMIN_COOKIE "session=admin"
extern bool victim_logged_in;

extern struct openjbod_settings stub_settings;
extern int power_sets, network_sets, user_creates;
extern char created_user[USERNAME_MAX_LEN];

/* What the other body-taking handlers did. */
extern int duty_sets, beacon_sets, cert_saves, cal_starts, cal_aborts, hw_resets;
extern int token_creates;
extern int restores, upgrades;
extern size_t stored_bytes;
extern bool restore_open;
extern uint8_t set_duty;
extern bool beacon;
extern char stored_cert[64], stored_key[64], token_label[64], session_user[64];
extern char kept_session[64];

void stub_reset(void);
/* Drain whatever an earlier test left in the handlers' static buffers. */
void flush_handlers(void);

#endif
