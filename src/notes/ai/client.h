/* client: Notes asking for an enhanced copy, with your own way to Gemini
 * (JnAiAccess: an API key, or your Google Cloud sign-in).
 *
 *   1. take your API key; or read your sign-in (ADC file) and trade it
 *      for a one-hour access token at Google (cached in memory, wiped
 *      when done);
 *   2. start the AI helper (journal-ai) with an empty environment, give
 *      it the key or the token, the note, its links and the ports it may
 *      use;
 *   3. read its answer.
 * A sign-in's refresh token and client secret never leave Notes; the
 * helper sees only the token. An API key has no short-lived stand-in, so
 * the helper gets the key itself, on its stdin, for that one run. A
 * JnEnhancer is what the window calls, so tests can put a stand-in in
 * its place. */
#pragma once

#include <gio/gio.h>
#include "aiproto.h"
#include "secretstore.h"

/* `answer` on success (markdown set) or `error`; both owned by the caller
 * of done for the call only. */
typedef void (*JnEnhanceDone) (const JnAiAnswer *answer, const char *error, gpointer user);

/* The way to Gemini: the first of these that is set up. */
typedef enum {
  JN_AI_SAVED_KEY, /* an API key in your login keyring (set_key) */
  JN_AI_ENV_KEY,   /* an API key in $GEMINI_API_KEY, or $GOOGLE_API_KEY */
  JN_AI_SIGN_IN,   /* your Google Cloud sign-in (gcloud's ADC file) */
  JN_AI_NONE       /* none: start () only says what to set up */
} JnAiAccess;

typedef struct JnEnhancer JnEnhancer;
struct JnEnhancer {
  void (*start) (JnEnhancer *self, const JnAiInput *input, char **links, GCancellable *cancel, JnEnhanceDone done,
                 gpointer user);
  JnAiAccess (*access) (JnEnhancer *self);
  /* Which model and with what, for the question before anything is sent:
   * "gemini-3.8-flash on Vertex AI, project p, with your Google Cloud
   * sign-in". Never the key itself. */
  char *(*describe) (JnEnhancer *self);
  /* Keeps an API key (as typed) in the login keyring; NULL forgets it.
   * FALSE, and why, if it is no key or the keyring will not take it: the
   * one kept before stays. */
  gboolean (*set_key) (JnEnhancer *self, const char *key, GError **error);
  void (*free) (JnEnhancer *self);
};

typedef struct {
  const char *helper;    /* journal-ai */
  const char *adc_file;  /* NULL: $GOOGLE_APPLICATION_CREDENTIALS or ~/.config/gcloud/... */
  const char *token_url; /* NULL: JN_TOKEN_URL */
  const char *api_base;  /* with a sign-in; NULL: https://aiplatform.googleapis.com/ */
  const char *key_api_base; /* with an API key; NULL: https://generativelanguage.googleapis.com/ */
  const char *project;   /* NULL: $GOOGLE_CLOUD_PROJECT, else the sign-in's quota project */
  guint16     ports[JN_AI_MAX_PORTS]; /* none given: 443 and 80 */
  gsize       n_ports;
  JnSecretStore keys;    /* the saved API key; all NULL: the login keyring */
} JnGeminiConfig;

/* The real enhancer: Gemini, through journal-ai. */
JnEnhancer *jn_gemini_enhancer_new (const JnGeminiConfig *config);
