/* secretstore: the secrets Notes keeps in your login keyring.
 *
 * Two of them, each an item of its own that you can see and delete in
 * the Passwords and Keys app: Google Drive's sign-in and a Gemini API
 * key. Neither is ever written to a file of Notes'. A JnSecretStore is
 * what the clients call, so tests can put a stand-in in its place. */
#pragma once

#include <glib.h>

typedef struct {
  char    *(*load)  (gpointer user);                      /* NULL if none */
  gboolean (*save)  (const char *secret, gpointer user);
  void     (*clear) (gpointer user);
  gpointer user;
} JnSecretStore;

typedef enum {
  JN_SECRET_DRIVE,  /* "Journal Notes: Google Drive", the refresh token */
  JN_SECRET_GEMINI  /* "Journal Notes: Gemini API key" */
} JnSecret;

/* The login keyring's item for `which`. */
JnSecretStore jn_keyring_store (JnSecret which);
