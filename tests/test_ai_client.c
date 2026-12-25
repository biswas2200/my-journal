/* Notes' AI client (src/notes/ai/client.c) against fake Google services
 * on this machine (token endpoint and Gemini), with the real helper.
 *
 * Checked: a token is fetched once and reused; the refresh token and
 * client secret go only to the token endpoint, never to Gemini or the
 * helper's side; a revoked sign-in, a missing sign-in, a missing project
 * or a missing helper each give one plain sentence. The first way to
 * Gemini that is set up is the one used (a saved API key, a key in the
 * environment, the sign-in), and nothing of the others is sent. */
#include <string.h>
#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include "cases.h"
#include "client.h"

#define REFRESH "1//0refresh-secret"
static char *base;
static GMutex lock;
static int token_hits, gemini_hits;
static gboolean revoked_signin;
static GString *gemini_seen; /* every address, header and body Gemini got */

static void
serve (SoupServer *server, SoupServerMessage *msg, const char *path, GHashTable *query, gpointer user)
{
  (void) server; (void) query; (void) user;
  g_mutex_lock (&lock);
  SoupMessageBody *b = soup_server_message_get_request_body (msg);
  soup_server_message_set_status (msg, 200, NULL);
  if (strcmp (path, "/token") == 0)
    {
      token_hits++;
      const char *ok = "{\"access_token\":\"ya29.fake\",\"expires_in\":3599}";
      const char *no = "{\"error\":\"invalid_grant\"}";
      if (revoked_signin)
        soup_server_message_set_status (msg, 400, NULL);
      gboolean has_refresh = b->data != NULL && strstr (b->data, "refresh_token=1%2F%2F0refresh-secret") != NULL;
      const char *r = revoked_signin ? no : has_refresh ? ok : "{\"error\":\"invalid_request\"}";
      soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_COPY, r, strlen (r));
    }
  else
    {
      gemini_hits++;
      g_string_append_printf (gemini_seen, "POST %s\n", path);
      SoupMessageHeadersIter it;
      const char *name, *value;
      soup_message_headers_iter_init (&it, soup_server_message_get_request_headers (msg));
      while (soup_message_headers_iter_next (&it, &name, &value))
        g_string_append_printf (gemini_seen, "%s: %s\n", name, value);
      g_string_append (gemini_seen, b->data != NULL ? b->data : "");
      const char *r = "{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"## Idea\\n- more [1]\"}]}}]}";
      soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_COPY, r, strlen (r));
    }
  g_mutex_unlock (&lock);
}

static gpointer
server_thread (gpointer data)
{
  GMainContext *ctx = data;
  g_main_context_push_thread_default (ctx);
  SoupServer *server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, NULL, serve, NULL, NULL);
  g_assert_true (soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
  GSList *uris = soup_server_get_uris (server);
  char *b = g_uri_to_string (uris->data);
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  g_atomic_pointer_set (&base, b);
  g_main_loop_run (g_main_loop_new (ctx, FALSE));
  return NULL;
}

typedef struct {
  gboolean finished;
  char    *markdown, *error;
} Result;

static void
on_done (const JnAiAnswer *a, const char *error, gpointer user)
{
  Result *r = user;
  r->finished = TRUE;
  r->markdown = g_strdup (a != NULL ? a->markdown : NULL);
  r->error = g_strdup (error);
}

static Result
enhance (JnEnhancer *e)
{
  Result r = { 0 };
  JnAiInput in = { "DSA", "Prefix sum", "now", "- pre[0] = 0", NULL, 0, NULL };
  char *links[] = { NULL };
  e->start (e, &in, links, NULL, on_done, &r);
  while (!r.finished)
    g_main_context_iteration (NULL, TRUE);
  return r;
}

/* ---- the stand-in keyring ------------------------------------------------ */

static char *kept;           /* what it holds, or NULL */
static gboolean keyring_down; /* will not save */
static int loads;

static char *
store_load (gpointer user)
{
  (void) user;
  loads++;
  return g_strdup (kept);
}

static gboolean
store_save (const char *secret, gpointer user)
{
  (void) user;
  if (keyring_down)
    return FALSE;
  g_free (kept);
  kept = g_strdup (secret);
  return TRUE;
}

static void
store_clear (gpointer user)
{
  (void) user;
  g_clear_pointer (&kept, g_free);
}

static char *adc_path;

static JnEnhancer *
client (const char *helper, const char *adc, const char *project)
{
  g_autofree char *token_url = g_strconcat (base, "token", NULL);
  g_autoptr (GUri) u = g_uri_parse (base, G_URI_FLAGS_NONE, NULL);
  JnGeminiConfig c = { 0 };
  c.helper = helper;
  c.adc_file = adc;
  c.token_url = token_url;
  c.api_base = base;
  c.key_api_base = base;
  c.project = project;
  c.ports[0] = (guint16) g_uri_get_port (u);
  c.n_ports = 1;
  c.keys = (JnSecretStore){ store_load, store_save, store_clear, NULL };
  return jn_gemini_enhancer_new (&c);
}

static void
write_adc (const char *json)
{
  g_assert_true (g_file_set_contents (adc_path, json, -1, NULL));
}

static void
test_client (gconstpointer helper)
{
  JrCases c = { "client", 0, 0 };
  write_adc ("{\"type\":\"authorized_user\",\"client_id\":\"id\",\"client_secret\":\"shh\",\"refresh_token\":\""
             REFRESH "\",\"quota_project_id\":\"proj\"}");
  JnEnhancer *e = client (helper, adc_path, NULL);
  g_autofree char *about = e->describe (e);
  jr_case (&c, "describe", strstr (about, "gemini-3.8-flash") != NULL && strstr (about, "proj") != NULL, "Got %s", about);

  Result r = enhance (e);
  jr_case (&c, "enhanced", g_strcmp0 (r.markdown, "## Idea\n- more [1]") == 0 && r.error == NULL, "Got %s / %s",
           r.markdown, r.error);
  g_free (r.markdown);
  g_free (r.error);
  r = enhance (e);
  g_mutex_lock (&lock);
  jr_case (&c, "token reused", token_hits == 1 && gemini_hits == 2, "Token %d, Gemini %d", token_hits, gemini_hits);
  jr_case (&c, "only the token reached Gemini", strstr (gemini_seen->str, "Bearer ya29.fake") != NULL &&
           strstr (gemini_seen->str, "refresh") == NULL && strstr (gemini_seen->str, "shh") == NULL &&
           strstr (gemini_seen->str, "x-goog-user-project: proj") != NULL, "Gemini saw: %.400s", gemini_seen->str);
  g_mutex_unlock (&lock);
  g_free (r.markdown);
  g_free (r.error);
  e->free (e);

  /* Revoked sign-in: one sentence, no secret in it. */
  revoked_signin = TRUE;
  e = client (helper, adc_path, NULL);
  r = enhance (e);
  jr_case (&c, "revoked", r.error != NULL && strstr (r.error, "gcloud auth application-default login") != NULL &&
           strstr (r.error, REFRESH) == NULL, "Got %s", r.error);
  g_free (r.error);
  e->free (e);
  revoked_signin = FALSE;

  /* Not signed in at all. */
  g_autofree char *missing = g_strconcat (adc_path, ".missing", NULL);
  e = client (helper, missing, NULL);
  r = enhance (e);
  jr_case (&c, "nothing set up: both ways named", r.error != NULL && strstr (r.error, "Paste an API key") != NULL &&
           strstr (r.error, "gcloud auth application-default login") != NULL, "Got %s", r.error);
  g_free (r.error);
  e->free (e);

  /* No project anywhere. */
  write_adc ("{\"type\":\"authorized_user\",\"client_id\":\"id\",\"client_secret\":\"shh\",\"refresh_token\":\"r\"}");
  g_unsetenv ("GOOGLE_CLOUD_PROJECT");
  e = client (helper, adc_path, NULL);
  r = enhance (e);
  jr_case (&c, "no project", r.error != NULL && strstr (r.error, "set-quota-project") != NULL, "Got %s", r.error);
  g_free (r.error);
  e->free (e);

  /* The helper is not installed. */
  write_adc ("{\"type\":\"authorized_user\",\"client_id\":\"id\",\"client_secret\":\"shh\",\"refresh_token\":\""
             REFRESH "\",\"quota_project_id\":\"proj\"}");
  e = client ("/nonexistent/journal-ai", adc_path, NULL);
  r = enhance (e);
  jr_case (&c, "helper missing", r.error != NULL && strstr (r.error, "missing") != NULL, "Got %s", r.error);
  g_free (r.error);
  e->free (e);
  jr_cases_done (&c);
}

/* ---- which way to Gemini --------------------------------------------------- */

#define SAVED  "AQ.MadeUp-saved-in-the-keyring-000000"
#define GEMINI "AQ.MadeUp-from-GEMINI_API_KEY-000000"
#define GOOGLE "AQ.MadeUp-from-GOOGLE_API_KEY-000000"
#define KEY_PATH "POST /v1beta/models/gemini-3.8-flash:generateContent\n"
#define SIGN_IN_PATH "POST /v1/projects/proj/locations/global/publishers/google/models/gemini-3.8-flash:generateContent\n"

static void
set_env (const char *name, const char *value)
{
  if (value != NULL)
    g_setenv (name, value, TRUE);
  else
    g_unsetenv (name);
}

static void
test_access (gconstpointer helper)
{
  static const struct {
    const char *name, *saved, *gemini, *google;
    gboolean    adc;
    JnAiAccess  want;
    const char *key;   /* the one Gemini must get, or NULL */
    const char *about; /* what the question before sending says */
  } t[] = {
    { "nothing",                    NULL, NULL, NULL, FALSE, JN_AI_NONE, NULL, "not set up" },
    { "the sign-in",                NULL, NULL, NULL, TRUE, JN_AI_SIGN_IN, NULL, "Vertex AI, project proj" },
    { "$GEMINI_API_KEY",            NULL, GEMINI, NULL, FALSE, JN_AI_ENV_KEY, GEMINI, "$GEMINI_API_KEY" },
    { "$GOOGLE_API_KEY",            NULL, NULL, GOOGLE, FALSE, JN_AI_ENV_KEY, GOOGLE, "$GOOGLE_API_KEY" },
    { "both: Gemini's own",         NULL, GEMINI, GOOGLE, FALSE, JN_AI_ENV_KEY, GEMINI, "$GEMINI_API_KEY" },
    { "a key before the sign-in",   NULL, GEMINI, NULL, TRUE, JN_AI_ENV_KEY, GEMINI, "$GEMINI_API_KEY" },
    { "a saved key",                SAVED, NULL, NULL, FALSE, JN_AI_SAVED_KEY, SAVED, "saved in your login keyring" },
    { "a saved key before all",     SAVED, GEMINI, GOOGLE, TRUE, JN_AI_SAVED_KEY, SAVED, "saved in your login keyring" },
    { "an empty variable is none",  NULL, "", "  ", TRUE, JN_AI_SIGN_IN, NULL, "Vertex AI" },
    { "empty, then the other",      NULL, "", GOOGLE, FALSE, JN_AI_ENV_KEY, GOOGLE, "$GOOGLE_API_KEY" },
    { "spaces around it",           NULL, " " GEMINI "\n", NULL, FALSE, JN_AI_ENV_KEY, GEMINI, "$GEMINI_API_KEY" },
  };
  JrCases c = { "access", 0, 0 };
  write_adc ("{\"type\":\"authorized_user\",\"client_id\":\"id\",\"client_secret\":\"shh\",\"refresh_token\":\""
             REFRESH "\",\"quota_project_id\":\"proj\"}");
  g_autofree char *missing = g_strconcat (adc_path, ".missing", NULL);
  for (gsize i = 0; i < G_N_ELEMENTS (t); i++)
    {
      g_free (kept);
      kept = g_strdup (t[i].saved);
      set_env ("GEMINI_API_KEY", t[i].gemini);
      set_env ("GOOGLE_API_KEY", t[i].google);
      g_mutex_lock (&lock);
      g_string_truncate (gemini_seen, 0);
      int tokens = token_hits, asked = gemini_hits;
      g_mutex_unlock (&lock);
      JnEnhancer *e = client (helper, t[i].adc ? adc_path : missing, NULL);
      JnAiAccess got = e->access (e);
      g_autofree char *about = e->describe (e);
      Result r = enhance (e);
      g_mutex_lock (&lock);
      tokens = token_hits - tokens;
      asked = gemini_hits - asked;
      g_autofree char *seen = g_strdup (gemini_seen->str);
      g_mutex_unlock (&lock);
      jr_case (&c, t[i].name, got == t[i].want, "Expected access %d  Got %d", t[i].want, got);
      jr_case (&c, t[i].name, strstr (about, t[i].about) != NULL && strstr (about, "MadeUp") == NULL,
               "Expected \"%s\"  Got %s", t[i].about, about);
      gboolean sent;
      if (t[i].want == JN_AI_NONE)
        sent = asked == 0 && tokens == 0 && r.error != NULL;
      else if (t[i].key == NULL)
        sent = asked == 1 && tokens == 1 && strstr (seen, SIGN_IN_PATH) != NULL && strstr (seen, "MadeUp") == NULL &&
               strstr (seen, "Bearer ya29.fake") != NULL;
      else
        {
          g_autofree char *header = g_strdup_printf ("x-goog-api-key: %s\n", t[i].key);
          const char *first = strstr (seen, "MadeUp");
          sent = asked == 1 && tokens == 0 && strstr (seen, KEY_PATH) != NULL && strstr (seen, header) != NULL &&
                 strstr (seen, "Bearer") == NULL && strstr (seen, "x-goog-user-project") == NULL &&
                 strstr (first + 1, "MadeUp") == NULL; /* once, and no other key */
        }
      jr_case (&c, t[i].name, sent, "Asked Gemini %d times, a token %d times; error %s; Gemini saw: %.300s", asked,
               tokens, r.error, seen);
      g_free (r.markdown);
      g_free (r.error);
      e->free (e);
    }

  /* A variable that cannot be a key: said, by its name; nothing is sent
   * and the sign-in is not used behind your back. */
  g_clear_pointer (&kept, g_free);
  g_setenv ("GEMINI_API_KEY", "MadeUp is my key", TRUE);
  g_unsetenv ("GOOGLE_API_KEY");
  g_mutex_lock (&lock);
  int asked = gemini_hits;
  g_mutex_unlock (&lock);
  JnEnhancer *e = client (helper, adc_path, NULL);
  Result r = enhance (e);
  g_mutex_lock (&lock);
  jr_case (&c, "a variable that is no key", e->access (e) == JN_AI_ENV_KEY && r.error != NULL && gemini_hits == asked &&
           strstr (r.error, "$GEMINI_API_KEY") != NULL && strstr (r.error, "MadeUp") == NULL, "Got %s", r.error);
  g_mutex_unlock (&lock);
  g_free (r.error);
  e->free (e);
  g_unsetenv ("GEMINI_API_KEY");
  jr_cases_done (&c);
}

/* Saving, replacing and forgetting a key while Notes runs. */
static void
test_saved_key (gconstpointer helper)
{
  JrCases c = { "saved key", 0, 0 };
  write_adc ("{\"type\":\"authorized_user\",\"client_id\":\"id\",\"client_secret\":\"shh\",\"refresh_token\":\""
             REFRESH "\",\"quota_project_id\":\"proj\"}");
  g_clear_pointer (&kept, g_free);
  loads = 0;
  JnEnhancer *e = client (helper, adc_path, "proj");
  jr_case (&c, "the keyring is not asked at the start", loads == 0, "Asked %d times", loads);
  jr_case (&c, "the sign-in, before", e->access (e) == JN_AI_SIGN_IN, "Got %d", e->access (e));

  g_autoptr (GError) error = NULL;
  gboolean ok = e->set_key (e, "  " SAVED "\n", &error);
  jr_case (&c, "saved, without the spaces", ok && error == NULL && g_strcmp0 (kept, SAVED) == 0 &&
           e->access (e) == JN_AI_SAVED_KEY, "Kept %s; access %d", kept, e->access (e));
  g_mutex_lock (&lock);
  g_string_truncate (gemini_seen, 0);
  g_mutex_unlock (&lock);
  Result r = enhance (e);
  g_mutex_lock (&lock);
  jr_case (&c, "used at once", r.markdown != NULL && strstr (gemini_seen->str, "x-goog-api-key: " SAVED) != NULL,
           "Error %s", r.error);
  g_mutex_unlock (&lock);
  g_free (r.markdown);
  g_free (r.error);
  jr_case (&c, "the keyring is asked once at most", loads <= 1, "Asked %d times", loads);

  ok = e->set_key (e, "not a key", &error);
  jr_case (&c, "not a key: said, the old one stays", !ok && error != NULL && g_strcmp0 (kept, SAVED) == 0 &&
           e->access (e) == JN_AI_SAVED_KEY, "Kept %s; %s", kept, error != NULL ? error->message : "no error");
  g_clear_error (&error);

  keyring_down = TRUE;
  ok = e->set_key (e, GEMINI, &error);
  jr_case (&c, "the keyring will not save: said, the old one stays", !ok && error != NULL &&
           strstr (error->message, "keyring") != NULL && strstr (error->message, "MadeUp") == NULL &&
           g_strcmp0 (kept, SAVED) == 0, "Got %s", error != NULL ? error->message : "no error");
  g_clear_error (&error);
  keyring_down = FALSE;

  ok = e->set_key (e, NULL, &error);
  jr_case (&c, "forgotten: back to the sign-in", ok && kept == NULL && e->access (e) == JN_AI_SIGN_IN, "Kept %s; access %d",
           kept, e->access (e));
  e->free (e);
  jr_cases_done (&c);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_assert_cmpint (argc, >, 1);
  /* The person running the tests may have a real key set. */
  g_unsetenv ("GEMINI_API_KEY");
  g_unsetenv ("GOOGLE_API_KEY");
  gemini_seen = g_string_new (NULL);
  g_autofree char *dir = g_dir_make_tmp ("ai-client-XXXXXX", NULL);
  adc_path = g_build_filename (dir, "adc.json", NULL);
  g_thread_new ("fake-google", server_thread, g_main_context_new ());
  while (g_atomic_pointer_get (&base) == NULL)
    g_usleep (1000);
  g_test_add_data_func ("/ai-client/flow", argv[1], test_client);
  g_test_add_data_func ("/ai-client/access", argv[1], test_access);
  g_test_add_data_func ("/ai-client/saved-key", argv[1], test_saved_key);
  int rc = g_test_run ();
  g_remove (adc_path);
  g_rmdir (dir);
  return rc;
}
