/* secretstore: see secretstore.h. */
#include "secretstore.h"

#include <libsecret/secret.h>

/* One item of the keyring. The names are how it is found again: changing
 * one loses what people have saved. */
typedef struct {
  SecretSchema schema;
  const char  *kind, *label;
} Item;

#define ITEM(name, kind, label)                                                 \
  { { name, SECRET_SCHEMA_NONE, { { "kind", SECRET_SCHEMA_ATTRIBUTE_STRING }, { "NULL", 0 } }, \
      0, NULL, NULL, NULL, NULL, NULL, NULL, NULL }, kind, label }

static const Item ITEMS[] = {
  [JN_SECRET_DRIVE] = ITEM ("io.github.biswas2200.Journal.Notes.Drive", "refresh", "Journal Notes: Google Drive"),
  [JN_SECRET_GEMINI] = ITEM ("io.github.biswas2200.Journal.Notes.Gemini", "key", "Journal Notes: Gemini API key"),
};

static char *
keyring_load (gpointer user)
{
  const Item *item = user;
  char *t = secret_password_lookup_sync (&item->schema, NULL, NULL, "kind", item->kind, NULL);
  char *out = g_strdup (t);
  secret_password_free (t); /* wipes it */
  return out;
}

static gboolean
keyring_save (const char *secret, gpointer user)
{
  const Item *item = user;
  return secret_password_store_sync (&item->schema, SECRET_COLLECTION_DEFAULT, item->label, secret, NULL, NULL,
                                     "kind", item->kind, NULL);
}

static void
keyring_clear (gpointer user)
{
  const Item *item = user;
  secret_password_clear_sync (&item->schema, NULL, NULL, "kind", item->kind, NULL);
}

JnSecretStore
jn_keyring_store (JnSecret which)
{
  return (JnSecretStore){ keyring_load, keyring_save, keyring_clear, (gpointer) &ITEMS[which] };
}
