/* aiproto: everything Notes and its AI helper say, as pure functions.
 *
 *   your Google sign-in (ADC)  ->  a token request  ->  a 1-hour token
 *   note + fetched sources     ->  the request to Gemini
 *   Gemini's answer            ->  Markdown, or a plain-words error
 *   Notes  --request-->  journal-ai  --answer-->  Notes   (JSON on pipes)
 *
 * Only the short-lived access token ever goes to the helper; the refresh
 * token and client secret stay in Notes, and no error message ever holds
 * a secret. Page text stays in the helper: the answer names each source
 * and whether it was used, nothing more. */
#pragma once

#include <glib.h>

#define JN_TOKEN_URL "https://oauth2.googleapis.com/token"
#define JN_AI_MODEL  "gemini-3.8-flash"
#define JN_AI_MAX_PORTS 8

/* ---- sign-in ---------------------------------------------------------- */

typedef struct {
  char *client_id, *client_secret, *refresh_token;
  char *project; /* quota_project_id; NULL if the file names none */
} JnAdc;

/* Reads ~/.config/gcloud/application_default_credentials.json
 * ("authorized_user", from gcloud auth application-default login). */
gboolean jn_adc_parse      (const char *json, gssize len, JnAdc *out, GError **error);
/* Wipes and frees the secrets. */
void     jn_adc_clear      (JnAdc *adc);
/* The x-www-form-urlencoded body for JN_TOKEN_URL. */
char    *jn_adc_token_form (const JnAdc *adc);
#define JN_TOKEN_MAX_SECONDS (24 * 60 * 60)
/* The access token from the token endpoint's answer (HTTP `status`);
 * *expires_in is its lifetime in seconds, 0 to JN_TOKEN_MAX_SECONDS. */
char    *jn_token_parse    (const char *json, gssize len, int status, gint64 *expires_in, GError **error);

/* ---- an API key instead of a sign-in ----------------------------------- */

#define JN_AI_KEY_MIN 20
#define JN_AI_KEY_MAX 512
/* The key as typed or pasted, without the spaces around it; NULL (and
 * why, never repeating it) if it cannot be one. Whether it works, only
 * Google knows. */
char *jn_ai_key_clean   (const char *typed, GError **error);
/* `text` with every copy of `secret` shown as "(hidden)": Google's own
 * error messages can repeat a key. NULL text gives NULL. */
char *jn_ai_hide_secret (const char *text, const char *secret);

/* ---- what goes to Gemini ------------------------------------------------ */

typedef struct {
  char *url;
  char *text;    /* the page as text, or NULL */
  char *problem; /* why it was not used, or NULL */
} JnAiSource;

typedef struct {
  const char        *subject, *topic, *span;
  const char        *note;      /* stored lines (noteline.h) */
  JnAiSource        *sources;
  gsize              n_sources;
  const char *const *style;     /* other notes of this person, NULL-terminated, or NULL */
} JnAiInput;

/* The generateContent request body (JSON). */
char *jn_ai_build_body     (const JnAiInput *in);
/* The Markdown Gemini wrote, from its answer (HTTP `status`). */
char *jn_ai_parse_response (const char *json, gssize len, int status, GError **error);
/* The enhanced copy as stored and shown: a header the app writes (title,
 * when, which model, the numbered sources and which were not used), then
 * the AI's Markdown without a title it may have repeated. */
char *jn_ai_enhanced_copy  (const char *topic, const char *subject, const char *span, const char *model,
                            const JnAiSource *sources, gsize n_sources, const char *markdown);

/* ---- Notes <-> helper ---------------------------------------------------- */

typedef struct {
  char      *endpoint;
  /* Exactly one of these: a sign-in's one-hour access token (with the
   * project it is used for), or an API key. */
  char      *token, *project;
  char      *key;
  guint16    ports[JN_AI_MAX_PORTS]; /* the only TCP ports the helper may connect to */
  gsize      n_ports;
  char     **links;                  /* the Sources lines, as typed */
  JnAiInput  input;                  /* sources are filled in by the helper */
} JnAiRequest;

/* The request as JSON for the helper's stdin, and back (refusing anything
 * that is not a whole, valid request). */
char    *jn_ai_request_to_json   (const JnAiRequest *r);
/* Strings in `out` are newly allocated: free them with jn_ai_request_clear. */
gboolean jn_ai_request_from_json (const char *json, gssize len, JnAiRequest *out, GError **error);
void     jn_ai_request_clear     (JnAiRequest *r);

typedef struct {
  char       *markdown, *model; /* on success */
  char       *error;            /* on failure */
  JnAiSource *sources;          /* url and problem only */
  gsize       n_sources;
} JnAiAnswer;

/* The helper's answer as JSON for its stdout, and back. */
char    *jn_ai_answer_to_json    (const char *markdown, const char *model, const JnAiSource *sources,
                                  gsize n_sources, const char *error);
gboolean jn_ai_answer_from_json  (const char *json, gssize len, JnAiAnswer *out, GError **error);
void     jn_ai_answer_clear      (JnAiAnswer *a);
