/* Notes' secrets in the login keyring (src/notes/secrets/secretstore.c).
 *
 * libsecret's own test backend keeps them in a file of this test's
 * private folder: the real keyring is never asked (and the session bus
 * it lives on is out of reach here).
 *
 * Checked: each secret comes back as saved; the two never mix; saving
 * again replaces; clearing one leaves the other; and the item a released
 * version wrote is still found, so nobody has to sign in again. */
#include <string.h>
#include <libsecret/secret.h>
#include "cases.h"
#include "secretstore.h"

static void
check (JrCases *c, const char *name, JnSecretStore s, const char *want)
{
  g_autofree char *got = s.load != NULL ? s.load (s.user) : g_strdup ("(no store)");
  jr_case (c, name, g_strcmp0 (got, want) == 0, "Expected %s  Got %s", want, got);
}

static gboolean
save (JnSecretStore s, const char *secret)
{
  return s.save != NULL && s.save (secret, s.user);
}

static void
test_store (void)
{
  JrCases c = { "secrets", 0, 0 };
  JnSecretStore drive = jn_keyring_store (JN_SECRET_DRIVE), gemini = jn_keyring_store (JN_SECRET_GEMINI);
  check (&c, "nothing yet (Drive)", drive, NULL);
  check (&c, "nothing yet (Gemini)", gemini, NULL);

  /* As 0.1.5 and 0.1.6 stored the Drive sign-in. */
  static const SecretSchema released = {
    "io.github.biswas2200.Journal.Notes.Drive", SECRET_SCHEMA_NONE,
    { { "kind", SECRET_SCHEMA_ATTRIBUTE_STRING }, { "NULL", 0 } }, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
  };
  g_autoptr (GError) error = NULL;
  g_assert_true (secret_password_store_sync (&released, SECRET_COLLECTION_DEFAULT, "Journal Notes: Google Drive",
                                             "1//0released", NULL, &error, "kind", "refresh", NULL));
  g_assert_no_error (error);
  check (&c, "0.1.6's sign-in is still found", drive, "1//0released");
  check (&c, "and is not taken for a key", gemini, NULL);

  jr_case (&c, "a key is saved", save (gemini, "AQ.first"), "Expected TRUE");
  check (&c, "the key", gemini, "AQ.first");
  check (&c, "the sign-in, untouched", drive, "1//0released");
  jr_case (&c, "saved again", save (gemini, "AQ.second") && save (drive, "1//0new"), "Expected TRUE");
  check (&c, "replaced (Gemini)", gemini, "AQ.second");
  check (&c, "replaced (Drive)", drive, "1//0new");

  if (drive.clear != NULL)
    drive.clear (drive.user);
  check (&c, "Drive signed out", drive, NULL);
  check (&c, "the key stays", gemini, "AQ.second");
  if (gemini.clear != NULL)
    gemini.clear (gemini.user);
  check (&c, "the key forgotten", gemini, NULL);
  jr_cases_done (&c);
}

int
main (int argc, char **argv)
{
  /* Before anything of libsecret runs. */
  g_autofree char *dir = g_dir_make_tmp ("secrets-XXXXXX", NULL);
  g_autofree char *file = g_build_filename (dir, "test.keyring", NULL);
  g_setenv ("SECRET_BACKEND", "file", TRUE);
  g_setenv ("SECRET_FILE_TEST_PATH", file, TRUE);
  g_setenv ("SECRET_FILE_TEST_PASSWORD", "test", TRUE);
  g_setenv ("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent", TRUE);
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/secrets/store", test_store);
  return g_test_run ();
}
