/* client: see client.h. */
#include "client.h"

#include <string.h>
#include <libsoup/soup.h>

#define SET_UP "Enhance needs a way to reach Gemini. Paste an API key in the \xe2\x96\xbe menu beside Enhance, or " \
               "sign in with: gcloud auth application-default login"

typedef struct {
  JnEnhancer   base;
  char        *helper, *adc_file, *token_url, *api_base, *key_api_base, *project;
  guint16      ports[JN_AI_MAX_PORTS];
  gsize        n_ports;
  SoupSession *session;
  char        *token;        /* cached access token */
  gint64       token_until;  /* monotonic seconds */
  JnSecretStore keys;
  char        *saved;        /* the key from the keyring, or NULL */
  gboolean     loaded;       /* the keyring has been asked */
} Gemini;

typedef struct {
  Gemini        *g;
  JnAiRequest    req;          /* strings owned here */
  GCancellable  *cancel;
  JnEnhanceDone  done;
  gpointer       user;
  GSubprocess   *proc;
} Job;

static void
wipe_free (char **s)
{
  if (*s != NULL)
    memset (*s, 0, strlen (*s));
  g_clear_pointer (s, g_free);
}

static void
job_finish (Job *job, const JnAiAnswer *answer, const char *error)
{
  job->done (answer, error, job->user);
  g_free (job->req.endpoint);
  g_free (job->req.project);
  wipe_free (&job->req.token);
  wipe_free (&job->req.key);
  g_strfreev (job->req.links);
  g_free ((char *) job->req.input.subject);
  g_free ((char *) job->req.input.topic);
  g_free ((char *) job->req.input.span);
  g_free ((char *) job->req.input.note);
  g_strfreev ((char **) job->req.input.style);
  g_clear_object (&job->cancel);
  g_clear_object (&job->proc);
  g_free (job);
}

static void
on_helper_done (GObject *src, GAsyncResult *res, gpointer data)
{
  Job *job = data;
  g_autofree char *out = NULL;
  g_autoptr (GError) error = NULL;
  if (!g_subprocess_communicate_utf8_finish (G_SUBPROCESS (src), res, &out, NULL, &error))
    {
      job_finish (job, NULL, g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) ? "Stopped."
                                                                                       : "The AI helper did not answer.");
      return;
    }
  JnAiAnswer a = { 0 };
  if (!jn_ai_answer_from_json (out, -1, &a, NULL))
    job_finish (job, NULL, "The AI helper stopped without an answer.");
  else if (a.markdown == NULL)
    job_finish (job, &a, a.error != NULL ? a.error : "The AI gave no answer.");
  else
    job_finish (job, &a, NULL);
  jn_ai_answer_clear (&a);
}

static void
run_helper (Job *job)
{
  GSubprocessLauncher *l = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                      G_SUBPROCESS_FLAGS_STDERR_SILENCE);
  /* Nothing of Notes' environment: only language and time zone. */
  const char *keep[] = { "LANG", "LC_ALL", "LC_MESSAGES", "TZ" };
  char *env[G_N_ELEMENTS (keep) + 1] = { NULL };
  gsize n = 0;
  for (gsize i = 0; i < G_N_ELEMENTS (keep); i++)
    if (g_getenv (keep[i]) != NULL)
      env[n++] = g_strdup_printf ("%s=%s", keep[i], g_getenv (keep[i]));
  g_subprocess_launcher_set_environ (l, env);
  for (gsize i = 0; i < n; i++)
    g_free (env[i]);
  g_autoptr (GError) error = NULL;
  job->proc = g_subprocess_launcher_spawn (l, &error, job->g->helper, NULL);
  g_object_unref (l);
  if (job->proc == NULL)
    {
      job_finish (job, NULL, "The AI helper is missing (reinstall Journal).");
      return;
    }
  g_autofree char *json = jn_ai_request_to_json (&job->req);
  g_subprocess_communicate_utf8_async (job->proc, json, job->cancel, on_helper_done, job);
  memset (json, 0, strlen (json)); /* it held the token or key */
}

static void
on_token (GObject *src, GAsyncResult *res, gpointer data)
{
  Job *job = data;
  SoupMessage *msg = soup_session_get_async_result_message (SOUP_SESSION (src), res);
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) body = soup_session_send_and_read_finish (SOUP_SESSION (src), res, &error);
  if (body == NULL)
    {
      g_autofree char *m = g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)
                             ? g_strdup ("Stopped.")
                             : g_strdup_printf ("Google's sign-in service could not be reached (%s).", error->message);
      job_finish (job, NULL, m);
      return;
    }
  gsize len = 0;
  const char *data_ = g_bytes_get_data (body, &len);
  gint64 expires = 0;
  char *token = jn_token_parse (data_, (gssize) len, (int) soup_message_get_status (msg), &expires, &error);
  if (token == NULL)
    {
      job_finish (job, NULL, error->message);
      return;
    }
  Gemini *g = job->g;
  wipe_free (&g->token);
  g->token = token;
  g->token_until = g_get_monotonic_time () / G_USEC_PER_SEC + MAX (expires - 120, 0); /* renew 2 min early */
  job->req.token = g_strdup (token);
  run_helper (job);
}

/* ---- which way to Gemini ------------------------------------------------ */

/* The keyring is asked once, the first time it matters. */
static const char *
saved_key (Gemini *g)
{
  if (!g->loaded)
    g->saved = g->keys.load (g->keys.user);
  g->loaded = TRUE;
  return g->saved;
}

/* The key in the environment, as it is there, and the variable's name.
 * Gemini's own variable first: $GOOGLE_API_KEY may be for something else
 * of Google's. */
static const char *
env_key (const char **name)
{
  static const char *const NAMES[] = { "GEMINI_API_KEY", "GOOGLE_API_KEY" };
  for (gsize i = 0; i < G_N_ELEMENTS (NAMES); i++)
    {
      const char *value = g_getenv (NAMES[i]);
      gsize blank = value != NULL ? strspn (value, " \t\r\n") : 0;
      if (value != NULL && value[blank] != '\0')
        {
          *name = NAMES[i];
          return value;
        }
    }
  return NULL;
}

static JnAiAccess
gemini_access (JnEnhancer *self)
{
  Gemini *g = (Gemini *) self;
  const char *name = NULL;
  if (saved_key (g) != NULL)
    return JN_AI_SAVED_KEY;
  if (env_key (&name) != NULL)
    return JN_AI_ENV_KEY;
  return g_file_test (g->adc_file, G_FILE_TEST_EXISTS) ? JN_AI_SIGN_IN : JN_AI_NONE;
}

static gboolean
gemini_set_key (JnEnhancer *self, const char *typed, GError **error)
{
  Gemini *g = (Gemini *) self;
  char *key = NULL;
  if (typed == NULL)
    g->keys.clear (g->keys.user);
  else
    {
      key = jn_ai_key_clean (typed, error);
      if (key == NULL)
        return FALSE;
      if (!g->keys.save (key, g->keys.user))
        {
          wipe_free (&key);
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Your login keyring would not keep the key. Unlock it in "
                       "the Passwords and Keys app, then save the key again.");
          return FALSE;
        }
    }
  wipe_free (&g->saved);
  g->saved = key;
  g->loaded = TRUE;
  return TRUE;
}

/* ---- asking --------------------------------------------------------------- */

/* With an API key: it goes to the helper as it is. `name` is the variable
 * it came from, NULL for the keyring's. */
static void
start_with_key (Job *job, const char *raw, const char *name)
{
  job->req.key = jn_ai_key_clean (raw, NULL);
  if (job->req.key == NULL)
    {
      g_autofree char *m = name != NULL
        ? g_strdup_printf ("$%s does not hold an API key. Set it to the key alone, or save a key in the \xe2\x96\xbe "
                           "menu beside Enhance.", name)
        : g_strdup ("What your login keyring holds is not an API key. Paste the key again in the \xe2\x96\xbe menu "
                    "beside Enhance.");
      job_finish (job, NULL, m);
      return;
    }
  job->req.endpoint = g_strdup_printf ("%sv1beta/models/%s:generateContent", job->g->key_api_base, JN_AI_MODEL);
  run_helper (job);
}

static void start_signed_in (Job *job);

static void
gemini_start (JnEnhancer *self, const JnAiInput *in, char **links, GCancellable *cancel, JnEnhanceDone done,
              gpointer user)
{
  Gemini *g = (Gemini *) self;
  Job *job = g_new0 (Job, 1);
  job->g = g;
  job->done = done;
  job->user = user;
  job->cancel = cancel != NULL ? g_object_ref (cancel) : g_cancellable_new ();
  job->req.input.subject = g_strdup (in->subject);
  job->req.input.topic = g_strdup (in->topic);
  job->req.input.span = g_strdup (in->span);
  job->req.input.note = g_strdup (in->note);
  job->req.input.style = (const char *const *) g_strdupv ((char **) in->style);
  job->req.links = g_strdupv (links);
  memcpy (job->req.ports, g->ports, sizeof g->ports);
  job->req.n_ports = g->n_ports;

  const char *name = NULL;
  JnAiAccess access = gemini_access (self);
  if (access == JN_AI_SAVED_KEY)
    start_with_key (job, saved_key (g), NULL);
  else if (access == JN_AI_ENV_KEY)
    {
      const char *key = env_key (&name);
      start_with_key (job, key, name);
    }
  else if (access == JN_AI_SIGN_IN)
    start_signed_in (job);
  else
    job_finish (job, NULL, SET_UP);
}

/* With the sign-in: a one-hour token first, unless one is still good. */
static void
start_signed_in (Job *job)
{
  Gemini *g = job->g;
  /* Read fresh each time (you may have signed in again). */
  g_autofree char *text = NULL;
  gsize len = 0;
  if (!g_file_get_contents (g->adc_file, &text, &len, NULL))
    {
      job_finish (job, NULL, SET_UP);
      return;
    }
  JnAdc adc = { 0 };
  g_autoptr (GError) error = NULL;
  gboolean read = jn_adc_parse (text, (gssize) len, &adc, &error);
  memset (text, 0, len);
  if (!read)
    {
      job_finish (job, NULL, error->message);
      return;
    }
  const char *project = g->project != NULL ? g->project : adc.project;
  if (project == NULL)
    {
      jn_adc_clear (&adc);
      job_finish (job, NULL, "No Google Cloud project is set. Set one with: gcloud auth application-default "
                             "set-quota-project PROJECT");
      return;
    }
  job->req.project = g_strdup (project);
  job->req.endpoint = g_strdup_printf ("%sv1/projects/%s/locations/global/publishers/google/models/%s:generateContent",
                                       g->api_base, project, JN_AI_MODEL);
  if (g->token != NULL && g_get_monotonic_time () / G_USEC_PER_SEC < g->token_until)
    {
      jn_adc_clear (&adc);
      job->req.token = g_strdup (g->token);
      run_helper (job);
      return;
    }
  g_autofree char *form = jn_adc_token_form (&adc);
  jn_adc_clear (&adc);
  SoupMessage *msg = soup_message_new ("POST", g->token_url);
  g_autoptr (GBytes) body = g_bytes_new (form, strlen (form));
  memset (form, 0, strlen (form));
  soup_message_set_request_body_from_bytes (msg, "application/x-www-form-urlencoded", body);
  soup_session_send_and_read_async (g->session, msg, G_PRIORITY_DEFAULT, job->cancel, on_token, job);
  g_object_unref (msg);
}

static char *
describe_sign_in (Gemini *g)
{
  g_autofree char *text = NULL;
  JnAdc adc = { 0 };
  const char *project = g->project;
  if (project == NULL && g_file_get_contents (g->adc_file, &text, NULL, NULL) && jn_adc_parse (text, -1, &adc, NULL))
    project = adc.project;
  char *d = g_strdup_printf ("%s on Vertex AI, project %s, with your Google Cloud sign-in", JN_AI_MODEL,
                             project != NULL ? project : "(none set)");
  if (text != NULL)
    memset (text, 0, strlen (text));
  jn_adc_clear (&adc);
  return d;
}

static char *
gemini_describe (JnEnhancer *self)
{
  const char *name = NULL;
  switch (gemini_access (self))
    {
    case JN_AI_SAVED_KEY:
      return g_strdup (JN_AI_MODEL " through the Gemini API, with the API key saved in your login keyring");
    case JN_AI_ENV_KEY:
      env_key (&name);
      return g_strdup_printf ("%s through the Gemini API, with the API key in $%s", JN_AI_MODEL, name);
    case JN_AI_SIGN_IN:
      return describe_sign_in ((Gemini *) self);
    default:
      return g_strdup (JN_AI_MODEL " (not set up yet)");
    }
}

static void
gemini_free (JnEnhancer *self)
{
  Gemini *g = (Gemini *) self;
  wipe_free (&g->token);
  wipe_free (&g->saved);
  g_free (g->helper);
  g_free (g->adc_file);
  g_free (g->token_url);
  g_free (g->api_base);
  g_free (g->key_api_base);
  g_free (g->project);
  g_clear_object (&g->session);
  g_free (g);
}

JnEnhancer *
jn_gemini_enhancer_new (const JnGeminiConfig *c)
{
  Gemini *g = g_new0 (Gemini, 1);
  g->base.start = gemini_start;
  g->base.access = gemini_access;
  g->base.describe = gemini_describe;
  g->base.set_key = gemini_set_key;
  g->base.free = gemini_free;
  g->helper = g_strdup (c->helper);
  const char *env_adc = g_getenv ("GOOGLE_APPLICATION_CREDENTIALS");
  g->adc_file = c->adc_file != NULL ? g_strdup (c->adc_file)
              : env_adc != NULL && *env_adc != '\0' ? g_strdup (env_adc)
              : g_build_filename (g_get_user_config_dir (), "gcloud", "application_default_credentials.json", NULL);
  g->token_url = g_strdup (c->token_url != NULL ? c->token_url : JN_TOKEN_URL);
  g->api_base = g_strdup (c->api_base != NULL ? c->api_base : "https://aiplatform.googleapis.com/");
  g->key_api_base = g_strdup (c->key_api_base != NULL ? c->key_api_base : "https://generativelanguage.googleapis.com/");
  g->keys = c->keys.load != NULL ? c->keys : jn_keyring_store (JN_SECRET_GEMINI);
  const char *env_project = g_getenv ("GOOGLE_CLOUD_PROJECT");
  g->project = g_strdup (c->project != NULL ? c->project : env_project != NULL && *env_project != '\0' ? env_project : NULL);
  if (c->n_ports > 0)
    {
      g->n_ports = MIN (c->n_ports, (gsize) JN_AI_MAX_PORTS);
      memcpy (g->ports, c->ports, g->n_ports * sizeof (guint16));
    }
  else
    {
      g->ports[0] = 443;
      g->ports[1] = 80;
      g->n_ports = 2;
    }
  g->session = soup_session_new_with_options ("timeout", 30, NULL);
  return (JnEnhancer *) g;
}
