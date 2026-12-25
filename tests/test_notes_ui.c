/* UI tests for Notes (src/notes/ui), on a private headless display.
 *
 * The editor is driven key by key, as a person types: characters go in
 * at the cursor, and Return, BackSpace, Tab, Shift+Tab and space first go
 * to the editor's key handler, then (if it does not take them) do what
 * GTK would. The whole test runs inside Notes' file lock, as the real
 * program does. */
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include "cases.h"
#include "report_button.h"
#include "clock_bar.h"
#include "editor.h"
#include "md_view.h"
#include "notebackup.h"
#include "noteexport.h"
#include "notes_window.h"
#include "notesjail.h"
#include "programs.h"

#if defined(__SANITIZE_ADDRESS__)
#define RUNNING_ON_SANITIZER 1
#else
#define RUNNING_ON_SANITIZER 0
#endif

static gboolean
stop_waiting (gpointer flag)
{
  *(gboolean *) flag = TRUE;
  return G_SOURCE_REMOVE;
}

static void
pump (int ms)
{
  gboolean done = FALSE;
  g_timeout_add (ms, stop_waiting, &done);
  while (!done)
    g_main_context_iteration (NULL, TRUE);
}

static GtkTextBuffer *
buf (JnEditor *e)
{
  return gtk_text_view_get_buffer (jn_editor_view (e));
}

/* One key, as GTK would handle it after the editor. */
static void
press (JnEditor *e, guint keyval, GdkModifierType state)
{
  if (jn_editor_key (e, keyval, state))
    return;
  GtkTextBuffer *b = buf (e);
  switch (keyval)
    {
    case GDK_KEY_space:  gtk_text_buffer_insert_interactive_at_cursor (b, " ", 1, TRUE); break;
    case GDK_KEY_Return: gtk_text_buffer_insert_interactive_at_cursor (b, "\n", 1, TRUE); break;
    case GDK_KEY_BackSpace:
      {
        GtkTextIter c;
        gtk_text_buffer_get_iter_at_mark (b, &c, gtk_text_buffer_get_insert (b));
        gtk_text_buffer_backspace (b, &c, TRUE, TRUE);
        break;
      }
    default: break;
    }
}

/* Types `text`: "⏎" Return, "⌫" BackSpace, "⇥" Tab, "⇤" Shift+Tab, " " a
 * space through the key handler; everything else is inserted. */
static void
type (JnEditor *e, const char *text)
{
  for (const char *p = text; *p != '\0'; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);
      if (c == 0x23CE)
        press (e, GDK_KEY_Return, 0);
      else if (c == 0x232B)
        press (e, GDK_KEY_BackSpace, 0);
      else if (c == 0x21E5)
        press (e, GDK_KEY_Tab, 0);
      else if (c == 0x21E4)
        press (e, GDK_KEY_ISO_Left_Tab, GDK_SHIFT_MASK);
      else if (c == ' ')
        press (e, GDK_KEY_space, 0);
      else
        {
          char ch[8];
          int n = g_unichar_to_utf8 (c, ch);
          gtk_text_buffer_insert_interactive_at_cursor (buf (e), ch, n, TRUE);
        }
      g_main_context_iteration (NULL, FALSE); /* lets the styles follow, as between real keys */
    }
}

static JnEditor *
new_editor (GtkWidget **window)
{
  *window = gtk_window_new ();
  JnEditor *e = JN_EDITOR (jn_editor_new ());
  gtk_window_set_child (GTK_WINDOW (*window), GTK_WIDGET (e));
  gtk_window_present (GTK_WINDOW (*window));
  pump (100);
  return e;
}

/* ---- the editor ---------------------------------------------------------- */

/* Every kind, and text that only looks like a kind, comes back exactly. */
static void
test_round_trip (void)
{
  static const char *bodies[] = {
    "",
    "plain",
    "# Prefix sum\n## Idea\n- pre[0] = 0\n  - build once\n→ each query is O(1)\nwhat about 2D?",
    "\\# not a heading\n\\- not a bullet\n\\→ not an arrow\n● typed glyph\n#tag",
    "- \n\n# \n→ ",
    "- unicode टिप्पणी ✓\n  - deeper",
  };
  GtkWidget *w;
  JnEditor *e = new_editor (&w);
  JrCases c = { "round trip", 0, 0 };
  for (gsize i = 0; i < G_N_ELEMENTS (bodies); i++)
    for (int md = 0; md < 2; md++)
      {
        jn_editor_set_markdown (e, md);
        jn_editor_load (e, bodies[i], "https://a\nhttps://b");
        pump (20);
        g_autofree char *got = jn_editor_body (e);
        g_autofree char *src = jn_editor_sources (e);
        jr_case (&c, md ? "markdown mode" : "formatted", g_strcmp0 (got, bodies[i]) == 0 &&
                 g_strcmp0 (src, "https://a\nhttps://b") == 0, "Input \"%s\"  Got \"%s\"", bodies[i], got);
      }
  jr_cases_done (&c);
  gtk_window_destroy (GTK_WINDOW (w));
}

/* Typing scripts and the stored lines they must give. */
static void
test_typing (void)
{
  static const struct { const char *name, *keys, *want; } t[] = {
    { "dash space makes a bullet",   "- pre[0] = 0",                     "- pre[0] = 0" },
    { "star space too",              "* x",                              "- x" },
    { "hash space makes a heading",  "# Prefix sum",                     "# Prefix sum" },
    { "two hashes a subheading",     "## Idea",                          "## Idea" },
    { "> makes an arrow",            "> O(1)",                           "→ O(1)" },
    { "-> too",                      "-> O(1)",                          "→ O(1)" },
    { "Enter continues a list",      "- a⏎b⏎c",                          "- a\n- b\n- c" },
    { "Enter on an empty item ends it", "- a⏎⏎after",                    "- a\nafter" },
    { "Tab indents a bullet",        "- a⏎⇥b",                           "- a\n  - b" },
    { "Enter keeps the indent",      "- a⏎⇥b⏎c",                         "- a\n  - b\n  - c" },
    { "Shift+Tab outdents",          "- a⏎⇥b⏎⇤c",                        "- a\n  - b\n- c" },
    { "Shift+Tab ends a bullet",     "- a⇤",                             "a" },
    { "Backspace after the bullet",  "- ⌫text",                          "text" },
    { "Backspace after a sub-bullet","- a⏎⇥⌫b",                          "- a\n- b" },
    { "Enter on plain text adds a line", "- a⏎⏎⏎b",                       "- a\n\nb" },
    { "Enter after a heading is text", "# Title⏎body",                   "# Title\nbody" },
    { "markers only at line start",  "a - b # c",                        "a - b # c" },
    { "a heading in an empty item",  "> a⏎## Doubts",                    "→ a\n## Doubts" },
    { "a bullet in an empty arrow",  "> a⏎- b",                          "→ a\n- b" },
    { "not inside an item's text",   "- a # b",                          "- a # b" },
    { "three hashes stay text",      "### x",                            "### x" },
    { "the whole note",              "# Prefix sum⏎## Idea⏎- pre[0] = 0⏎⇥build once⏎⏎> each query is O(1)",
                                     "# Prefix sum\n## Idea\n- pre[0] = 0\n  - build once\n→ each query is O(1)" },
  };
  GtkWidget *w;
  JnEditor *e = new_editor (&w);
  JrCases c = { "typing", 0, 0 };
  for (gsize i = 0; i < G_N_ELEMENTS (t); i++)
    {
      jn_editor_load (e, "", "");
      jn_editor_focus (e);
      type (e, t[i].keys);
      pump (10);
      g_autofree char *got = jn_editor_body (e);
      jr_case (&c, t[i].name, g_strcmp0 (got, t[i].want) == 0, "Keys \"%s\"  Expected \"%s\"  Got \"%s\"", t[i].keys,
               t[i].want, got);
    }
  jr_cases_done (&c);
  gtk_window_destroy (GTK_WINDOW (w));
}

/* Undo takes back a conversion in one step. */
static void
test_undo (void)
{
  GtkWidget *w;
  JnEditor *e = new_editor (&w);
  jn_editor_load (e, "", "");
  type (e, "- a");
  GtkTextBuffer *b = buf (e);
  gtk_text_buffer_undo (b); /* the "a" */
  gtk_text_buffer_undo (b); /* the bullet, back to "-" */
  g_autofree char *got = jn_editor_body (e);
  g_assert_cmpstr (got, ==, "-");
  gtk_window_destroy (GTK_WINDOW (w));
}

/* The cursor never stops inside a bullet or a heading marker. */
static void
test_cursor_skips_prefix (void)
{
  GtkWidget *w;
  JnEditor *e = new_editor (&w);
  jn_editor_load (e, "text\n- bullet\n# heading", "");
  GtkTextBuffer *b = buf (e);
  JrCases c = { "cursor", 0, 0 };
  for (int line = 1; line <= 2; line++)
    {
      GtkTextIter it;
      gtk_text_buffer_get_iter_at_line (b, &it, line);
      gtk_text_buffer_place_cursor (b, &it); /* a click at the very start */
      GtkTextIter got;
      gtk_text_buffer_get_iter_at_mark (b, &got, gtk_text_buffer_get_insert (b));
      jr_case (&c, line == 1 ? "bullet" : "heading", gtk_text_iter_get_line_offset (&got) == (line == 1 ? 2 : 1),
               "Expected after the prefix  Got offset %d", gtk_text_iter_get_line_offset (&got));
      g_assert_cmpint (jn_editor_kind_at_cursor (e), ==, line == 1 ? JN_BULLET : JN_HEADING);
    }
  /* Left from the start of the text goes on to the line above. */
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_line_offset (b, &it, 1, 2);
  gtk_text_buffer_place_cursor (b, &it);
  gtk_text_buffer_get_iter_at_line_offset (b, &it, 1, 1);
  gtk_text_buffer_place_cursor (b, &it);
  GtkTextIter got;
  gtk_text_buffer_get_iter_at_mark (b, &got, gtk_text_buffer_get_insert (b));
  jr_case (&c, "left goes up", gtk_text_iter_get_line (&got) == 0 && gtk_text_iter_ends_line (&got),
           "Expected the end of line 0  Got line %d offset %d", gtk_text_iter_get_line (&got),
           gtk_text_iter_get_line_offset (&got));
  /* Enter before a heading's text opens a line above it. */
  jn_editor_load (e, "# Title\n- item", "");
  for (int line = 0; line <= 2; line += 2) /* the item is line 2 once a line is above the title */
    {
      gtk_text_buffer_get_iter_at_line (b, &it, line);
      gtk_text_buffer_place_cursor (b, &it); /* lands after the prefix */
      press (e, GDK_KEY_Return, 0);
    }
  g_autofree char *above = jn_editor_body (e);
  jr_case (&c, "Enter before the text", g_strcmp0 (above, "\n# Title\n\n- item") == 0, "Got \"%s\"", above);
  jr_cases_done (&c);
  gtk_window_destroy (GTK_WINDOW (w));
}

/* The toolbar changes every selected line, in both modes. */
static void
test_toolbar (void)
{
  GtkWidget *w;
  JnEditor *e = new_editor (&w);
  JrCases c = { "toolbar", 0, 0 };
  for (int md = 0; md < 2; md++)
    {
      jn_editor_set_markdown (e, md);
      jn_editor_load (e, "one\ntwo\nthree\nfour", "");
      GtkTextBuffer *b = buf (e);
      GtkTextIter a, z;
      gtk_text_buffer_get_iter_at_line (b, &a, 1);
      gtk_text_buffer_get_iter_at_line (b, &z, 3); /* ends at the start of "four": not that line */
      gtk_text_buffer_select_range (b, &a, &z);
      jn_editor_set_kind (e, JN_BULLET);
      g_autofree char *got = jn_editor_body (e);
      jr_case (&c, md ? "markdown" : "formatted", g_strcmp0 (got, "one\n- two\n- three\nfour") == 0, "Got \"%s\"", got);
      gtk_text_buffer_get_iter_at_line (b, &a, 2);
      gtk_text_buffer_place_cursor (b, &a);
      jn_editor_set_kind (e, JN_HEADING);
      g_autofree char *got2 = jn_editor_body (e);
      jr_case (&c, md ? "markdown, one line" : "formatted, one line",
               g_strcmp0 (got2, "one\n- two\n# three\nfour") == 0, "Got \"%s\"", got2);
    }
  jr_cases_done (&c);
  gtk_window_destroy (GTK_WINDOW (w));
}

/* Markdown typed by hand reads back into formats. */
static void
test_markdown_mode (void)
{
  GtkWidget *w;
  JnEditor *e = new_editor (&w);
  jn_editor_load (e, "# Title\n- a", "");
  jn_editor_set_markdown (e, TRUE);
  GtkTextBuffer *b = buf (e);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter (b, &end);
  gtk_text_buffer_insert (b, &end, "\n\t* deep\n+ plus\n-> so", -1);
  jn_editor_set_markdown (e, FALSE);
  g_autofree char *got = jn_editor_body (e);
  g_assert_cmpstr (got, ==, "# Title\n- a\n  - deep\n- plus\n→ so");
  gtk_window_destroy (GTK_WINDOW (w));
}

/* Markdown mode shows the note formatted beside what is typed, and keeps
 * up with typing; outside Markdown mode there is no preview. */
static void
test_markdown_preview (void)
{
  GtkWidget *w;
  JnEditor *e = new_editor (&w);
  JnMdView *pv = jn_editor_preview (e);
  jn_editor_load (e, "# Title\n- a **bold** point\n→ so", "");
  g_assert_false (gtk_widget_is_visible (GTK_WIDGET (pv)));
  jn_editor_set_markdown (e, TRUE);
  pump (100);
  g_assert_true (gtk_widget_is_visible (GTK_WIDGET (pv)));
  GtkTextBuffer *pb = gtk_text_view_get_buffer (GTK_TEXT_VIEW (pv));
  GtkTextIter a, z;
  gtk_text_buffer_get_bounds (pb, &a, &z);
  g_autofree char *shown = gtk_text_buffer_get_text (pb, &a, &z, FALSE);
  g_assert_nonnull (strstr (shown, "Title"));
  g_assert_nonnull (strstr (shown, "bold point"));
  g_assert_null (strstr (shown, "# "));
  g_assert_null (strstr (shown, "**"));
  g_assert_null (strstr (shown, "- a"));
  /* Typing shows up in the preview shortly after. */
  GtkTextIter end;
  gtk_text_buffer_get_end_iter (buf (e), &end);
  gtk_text_buffer_insert (buf (e), &end, "\n## Later part", -1);
  pump (600);
  g_assert_cmpstr (jn_md_view_get_markdown (pv), ==, "# Title\n- a **bold** point\n→ so\n## Later part");
  jn_editor_set_markdown (e, FALSE);
  g_assert_false (gtk_widget_is_visible (GTK_WIDGET (pv)));
  gtk_window_destroy (GTK_WINDOW (w));
}

/* ---- the window ------------------------------------------------------------ */

typedef struct {
  int calls, code;
} Left;

static void
on_left (int code, gpointer user)
{
  Left *l = user;
  l->calls++;
  l->code = code;
}

static void
tally (gint64 id, gint64 started, gint64 ended, gpointer user)
{
  (void) id; (void) started; (void) ended;
  (*(int *) user)++;
}

static int
sessions_of (JnDb *db, gint64 topic)
{
  int n = 0;
  jn_db_foreach_session (db, topic, tally, &n);
  return n;
}

static GtkWidget *
find_button (GtkWidget *root, const char *label)
{
  if (GTK_IS_BUTTON (root) && g_strcmp0 (gtk_button_get_label (GTK_BUTTON (root)), label) == 0)
    return root;
  for (GtkWidget *c = gtk_widget_get_first_child (root); c != NULL; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *f = find_button (c, label);
      if (f != NULL)
        return f;
    }
  return NULL;
}

static void
test_window_flow (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  g_autofree char *exports = g_build_filename (dir, "exports", NULL);
  JnDb *db = jn_db_open (path, NULL);
  JnWindow *win = jn_window_new (NULL, db, exports);
  gtk_window_present (GTK_WINDOW (win));
  pump (200);
  JnEditor *e = jn_window_editor (win);

  /* A subject and a topic; opening the topic creates nothing yet. */
  gint64 dsa = jn_window_add_subject (win, "DSA");
  g_assert_cmpint (dsa, >, 0);
  g_assert_cmpint (jn_window_add_subject (win, "dsa"), ==, 0); /* taken */
  gint64 prefix = jn_window_add_topic (win, "Prefix sum");
  g_assert_cmpint (prefix, >, 0);
  g_assert_cmpint (jn_window_topic (win), ==, prefix);
  g_assert_cmpint (jn_window_session (win), ==, 0);
  g_assert_cmpint (sessions_of (db, prefix), ==, 0);

  /* The first keystroke starts the session; it saves a second later. */
  jn_editor_focus (e);
  type (e, "# Prefix sum⏎- pre[0] = 0");
  gint64 first = jn_window_session (win);
  g_assert_cmpint (first, >, 0);
  gtk_text_buffer_set_text (gtk_text_view_get_buffer (jn_editor_sources_view (e)), "https://cp-algorithms.com", -1);
  pump (1300);
  JnSession s = { 0 };
  g_assert_true (jn_db_get_session (db, first, &s));
  g_assert_cmpstr (s.body, ==, "# Prefix sum\n- pre[0] = 0");
  g_assert_cmpstr (s.sources, ==, "https://cp-algorithms.com");
  jn_session_clear (&s);

  /* Typed just before switching topics: saved without waiting. */
  type (e, "⏎range sum");
  gint64 sliding = jn_window_add_topic (win, "Sliding window");
  g_assert_cmpint (jn_window_topic (win), ==, sliding);
  g_assert_true (jn_db_get_session (db, first, &s));
  g_assert_cmpstr (s.body, ==, "# Prefix sum\n- pre[0] = 0\n- range sum");
  jn_session_clear (&s);

  /* Looking at a topic and leaving it adds no empty session. */
  jn_window_open_topic (win, prefix);
  g_assert_cmpint (sessions_of (db, sliding), ==, 0);
  /* A new session, left empty, is dropped too. */
  jn_window_open_session (win, first);
  jn_window_new_session (win);
  type (e, "x⌫");
  g_assert_cmpint (sessions_of (db, prefix), ==, 2);
  jn_window_open_session (win, first);
  g_assert_cmpint (sessions_of (db, prefix), ==, 1);
  g_autofree char *body = jn_editor_body (e);
  g_assert_cmpstr (body, ==, "# Prefix sum\n- pre[0] = 0\n- range sum");

  /* Export: the topic as Markdown in <exports>/DSA/Prefix sum.md. */
  g_autoptr (GError) error = NULL;
  g_autofree char *file = jn_window_export (win, &error);
  g_assert_no_error (error);
  g_autofree char *want_path = g_build_filename (exports, "DSA", "Prefix sum.md", NULL);
  g_assert_cmpstr (file, ==, want_path);
  g_autofree char *md = NULL;
  g_assert_true (g_file_get_contents (file, &md, NULL, NULL));
  g_assert_true (g_str_has_prefix (md, "# Prefix sum\n\nSubject: DSA\n\n## "));
  g_assert_nonnull (strstr (md, "Sources:\n- <https://cp-algorithms.com>\n\n### Prefix sum\n- pre[0] = 0\n- range sum\n"));

  /* Home: saves, reports where to go, closes. */
  Left left = { 0, -1 };
  jn_window_set_navigation (win, on_left, &left);
  type (e, "⏎last line");
  GtkWidget *home = find_button (GTK_WIDGET (win), "Home");
  g_assert_nonnull (home);
  g_object_add_weak_pointer (G_OBJECT (win), (gpointer *) &win);
  g_signal_emit_by_name (home, "clicked");
  pump (100);
  g_assert_null (win);
  g_assert_cmpint (left.calls, ==, 1);
  g_assert_cmpint (left.code, ==, JR_EXIT_HOME);
  db = jn_db_open (path, NULL);
  g_assert_true (jn_db_get_session (db, first, &s));
  g_assert_cmpstr (s.body, ==, "# Prefix sum\n- pre[0] = 0\n- range sum\n- last line"); /* the list goes on */
  jn_session_clear (&s);
  jn_db_close (db);

  g_remove (file);
  g_autofree char *sub = g_path_get_dirname (file);
  g_rmdir (sub);
  g_rmdir (exports);
  g_remove (path);
  g_rmdir (dir);
}

/* The enhanced copy shown formatted: no markup left on screen, links
 * with their address, a clean diagram drawn, an unsafe one refused. */
static void
test_md_view (void)
{
  /* As in the window: inside a scrolled view, a fixed width. */
  GtkWidget *w = gtk_window_new ();
  gtk_window_set_default_size (GTK_WINDOW (w), 520, 600);
  JnMdView *v = JN_MD_VIEW (jn_md_view_new ());
  GtkWidget *scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), GTK_WIDGET (v));
  gtk_window_set_child (GTK_WINDOW (w), scroll);
  gtk_window_present (GTK_WINDOW (w));
  static const char md[] =
    "# Prefix sum (enhanced)\n"
    "\n"
    "## Idea\n"
    "- pre[i] is a **sum** of the first *i* items [1]\n"
    "  - build it once\n"
    "→ each query is `O(1)`\n"
    "1. read the input\n"
    "See [USACO](https://usaco.guide/silver/prefix-sums).\n"
    "```python\n"
    "def psum(a):\n"
    "    return a\n"
    "```\n"
    "```svg\n"
    "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"200\" height=\"60\"><script>x()</script>"
    "<rect x=\"5\" y=\"5\" width=\"100\" height=\"30\" fill=\"#93c5fd\"/></svg>\n"
    "```\n"
    "```svg\n"
    "<!DOCTYPE svg [<!ENTITY a \"x\">]><svg xmlns=\"http://www.w3.org/2000/svg\"><text>&a;</text></svg>\n"
    "```\n"
    "---\n";
  jn_md_view_set_markdown (v, md);
  pump (100);
  GtkTextBuffer *b = gtk_text_view_get_buffer (GTK_TEXT_VIEW (v));
  GtkTextIter a, z;
  gtk_text_buffer_get_bounds (b, &a, &z);
  g_autofree char *shown = gtk_text_buffer_get_text (b, &a, &z, FALSE);
  JrCases c = { "md view", 0, 0 };
  static const char *absent[] = { "##", "**", "```", "<svg", "](http", "script" };
  for (gsize i = 0; i < G_N_ELEMENTS (absent); i++)
    jr_case (&c, absent[i], strstr (shown, absent[i]) == NULL, "Expected no \"%s\" on screen: %s", absent[i], shown);
  static const char *present[] = { "Prefix sum (enhanced)", "\xe2\x97\x8f pre[i] is a sum of the first i items [1]",
                                   "\xe2\x97\xa6 build it once", "\xe2\x86\x92 each query is O(1)", "1. read the input",
                                   "See USACO.", "python\ndef psum(a):\n    return a", "did not pass the safety check" };
  for (gsize i = 0; i < G_N_ELEMENTS (present); i++)
    jr_case (&c, present[i], strstr (shown, present[i]) != NULL, "Expected \"%s\" on screen: %s", present[i], shown);
  int refused = 0;
  jr_case (&c, "one diagram drawn, one refused", jn_md_view_diagrams (v, &refused) == 1 && refused == 1,
           "Got %d drawn, %d refused", jn_md_view_diagrams (v, NULL), refused);
  const char *usaco = strstr (shown, "USACO");
  int at = usaco != NULL ? (int) g_utf8_pointer_to_offset (shown, usaco) : 0;
  jr_case (&c, "the link has its address", g_strcmp0 (jn_md_view_link_at (v, at), "https://usaco.guide/silver/prefix-sums") == 0,
           "Got %s", jn_md_view_link_at (v, at));
  jr_case (&c, "plain text is no link", jn_md_view_link_at (v, 0) == NULL, "Expected none");
  /* The title is set large. */
  GtkTextIter first;
  gtk_text_buffer_get_start_iter (b, &first);
  GSList *tags = gtk_text_iter_get_tags (&first);
  double scale = 1.0;
  for (GSList *l = tags; l != NULL; l = l->next)
    {
      gboolean set = FALSE;
      double sc = 1.0;
      g_object_get (l->data, "scale-set", &set, "scale", &sc, NULL);
      if (set)
        scale = MAX (scale, sc);
    }
  g_slist_free (tags);
  jr_case (&c, "title is large", scale > 1.3, "Got scale %.2f", scale);
  jr_case (&c, "markdown kept", g_strcmp0 (jn_md_view_get_markdown (v), md) == 0, "Expected the source kept");
  /* A diagram wider than the view is scaled down: the view never needs
   * more width than it has (else the pane would run off the window). */
  jn_md_view_set_markdown (v, "```svg\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1200\" height=\"300\">"
                              "<rect width=\"1200\" height=\"300\" fill=\"#93c5fd\"/></svg>\n```\n");
  pump (200);
  int need = 0, room = 520; /* the window's width above; GTK would grow it to fit */
  gtk_widget_measure (GTK_WIDGET (v), GTK_ORIENTATION_HORIZONTAL, -1, &need, NULL, NULL, NULL);
  jr_case (&c, "wide diagram fits", need <= room, "Needs %d px, the pane has %d px", need, room);
  jr_cases_done (&c);
  gtk_window_destroy (GTK_WINDOW (w));
}

/* ---- the AI: a stand-in that records what it is sent ------------------ */

typedef struct {
  JnEnhancer    base;
  int           calls;
  char         *note, *subject, *topic, *links, *style;
  const char   *reply, *error;
  gboolean      hold;  /* does not answer until fake_answer (held) */
  struct FakeCall *held;
  JnAiAccess    access;
  char         *key;       /* the last one saved */
  const char   *key_error; /* why the next one is not */
} Fake;

typedef struct FakeCall {
  Fake         *f;
  JnEnhanceDone done;
  gpointer      user;
} FakeCall;

static gboolean
fake_answer (gpointer data)
{
  FakeCall *c = data;
  JnAiSource src[] = { { (char *) "https://cp-algorithms.com/prefix", NULL, NULL },
                       { (char *) "ftp://old", NULL, (char *) "only http and https links are fetched" } };
  gsize n = c->f->links != NULL && *c->f->links != '\0' ? 2 : 0; /* no links, no sources */
  JnAiAnswer a = { (char *) c->f->reply, (char *) "gemini-3.8-flash", NULL, src, n };
  c->done (c->f->error == NULL ? &a : NULL, c->f->error, c->user);
  g_free (c);
  return G_SOURCE_REMOVE;
}

static void
fake_start (JnEnhancer *self, const JnAiInput *in, char **links, GCancellable *cancel, JnEnhanceDone done,
            gpointer user)
{
  (void) cancel;
  Fake *f = (Fake *) self;
  f->calls++;
  g_free (f->note);
  g_free (f->subject);
  g_free (f->topic);
  g_free (f->links);
  g_free (f->style);
  f->note = g_strdup (in->note);
  f->subject = g_strdup (in->subject);
  f->topic = g_strdup (in->topic);
  f->links = g_strjoinv ("|", links);
  f->style = g_strjoinv ("|", (char **) in->style);
  FakeCall *c = g_new0 (FakeCall, 1);
  c->f = f;
  c->done = done;
  c->user = user;
  if (f->hold)
    f->held = c;
  else
    g_timeout_add (50, fake_answer, c); /* answers later, like the real one */
}

static char *
fake_describe (JnEnhancer *self)
{
  (void) self;
  return g_strdup ("a stand-in AI");
}

static JnAiAccess
fake_access (JnEnhancer *self)
{
  return ((Fake *) self)->access;
}

static gboolean
fake_set_key (JnEnhancer *self, const char *key, GError **error)
{
  Fake *f = (Fake *) self;
  if (key != NULL && f->key_error != NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, f->key_error);
      return FALSE;
    }
  g_free (f->key);
  f->key = g_strdup (key);
  f->access = key != NULL ? JN_AI_SAVED_KEY : JN_AI_NONE;
  return TRUE;
}

static void
fake_free (JnEnhancer *self)
{
  (void) self; /* the test owns it */
}

/* Answers with `reply`, reached with a Google Cloud sign-in. */
#define FAKE_AI(text) \
  { .base = { fake_start, fake_access, fake_describe, fake_set_key, fake_free }, .reply = text, .access = JN_AI_SIGN_IN }

static void
close_other_windows (GtkWindow *keep)
{
  GList *all = gtk_window_list_toplevels ();
  for (GList *l = all; l != NULL; l = l->next)
    if (l->data != keep && gtk_widget_get_visible (l->data))
      gtk_window_destroy (l->data);
  g_list_free (all);
}

static GtkWidget *
find_row_label (GtkWidget *root, const char *text)
{
  if (GTK_IS_LABEL (root) && g_strcmp0 (gtk_label_get_text (GTK_LABEL (root)), text) == 0)
    return root;
  for (GtkWidget *c = gtk_widget_get_first_child (root); c != NULL; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *f = find_row_label (c, text);
      if (f != NULL)
        return f;
    }
  return NULL;
}

static void
test_enhance (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-ai-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  JnDb *db = jn_db_open (path, NULL);
  /* Another topic's note: a sample of how this person writes. */
  gint64 s0 = jn_db_add_subject (db, "OS"), t0 = jn_db_add_topic (db, s0, "Paging");
  gint64 old = jn_db_start_session (db, t0, 100);
  jn_db_save_session (db, old, "- pages are fixed-size blocks", "", 200);
  JnWindow *win = jn_window_new (NULL, db, dir);
  Fake fake = FAKE_AI ("## Idea\n- more [1]");
  jn_window_set_enhancer (win, &fake.base);
  gtk_window_present (GTK_WINDOW (win));
  pump (200);
  JnEditor *e = jn_window_editor (win);

  gint64 dsa = jn_window_add_subject (win, "DSA");
  g_assert_cmpint (dsa, >, 0);
  jn_window_add_topic (win, "Prefix sum");
  g_assert_false (jn_window_enhance (win)); /* nothing written yet */
  g_assert_cmpint (fake.calls, ==, 0);
  type (e, "# Prefix sum⏎- pre[0] = 0");
  gtk_text_buffer_set_text (gtk_text_view_get_buffer (jn_editor_sources_view (e)), "https://cp-algorithms.com/prefix\nftp://old", -1);
  gint64 session = jn_window_session (win);

  /* The first time, it asks; nothing goes anywhere until you say yes. */
  g_assert_false (jn_window_enhance (win));
  pump (200);
  g_assert_cmpint (fake.calls, ==, 0);
  close_other_windows (GTK_WINDOW (win)); /* "Cancel" */
  pump (100);
  g_assert_cmpint (fake.calls, ==, 0);
  g_assert_null (jn_db_get_setting (db, "ai_consent"));

  /* Once agreed: the note, its links and a style sample go to the AI. */
  jn_db_set_setting (db, "ai_consent", "yes");
  g_assert_true (jn_window_enhance (win));
  g_assert_true (jn_window_is_enhancing (win));
  g_assert_false (jn_window_enhance (win)); /* one at a time */
  g_assert_cmpint (fake.calls, ==, 1);
  g_assert_cmpstr (fake.note, ==, "# Prefix sum\n- pre[0] = 0");
  g_assert_cmpstr (fake.subject, ==, "DSA");
  g_assert_cmpstr (fake.topic, ==, "Prefix sum");
  g_assert_cmpstr (fake.links, ==, "https://cp-algorithms.com/prefix|ftp://old");
  g_assert_cmpstr (fake.style, ==, "- pages are fixed-size blocks");

  /* Writing goes on meanwhile; the answer lands next to the note. */
  type (e, "⏎range sums");
  pump (300);
  g_assert_false (jn_window_is_enhancing (win));
  /* The list offers the topic reference as soon as the copy is in. */
  g_assert_nonnull (find_row_label (GTK_WIDGET (win), "\xe2\x98\x85 Topic reference"));
  g_autofree char *shown = jn_window_enhanced_text (win);
  g_assert_nonnull (shown);
  g_assert_true (g_str_has_prefix (shown, "# Prefix sum (enhanced)\n\nDSA \xc2\xb7 studied "));
  g_assert_nonnull (strstr (shown, "1. <https://cp-algorithms.com/prefix>\n2. <ftp://old> (not used: only http"));
  g_assert_nonnull (strstr (shown, "## Idea\n- more [1]\n"));
  g_autofree char *model = NULL;
  g_autofree char *stored = jn_db_get_enhanced (db, session, &model, NULL);
  g_assert_cmpstr (stored, ==, shown);
  g_assert_cmpstr (model, ==, "gemini-3.8-flash");
  /* Your note is untouched by it. */
  g_autofree char *body = jn_editor_body (e);
  g_assert_cmpstr (body, ==, "# Prefix sum\n- pre[0] = 0\n- range sums");

  /* Elsewhere and back: the copy comes back with its session. */
  jn_window_open_session (win, old);
  g_assert_null (jn_window_enhanced_text (win));
  jn_window_open_session (win, session);
  g_autofree char *again = jn_window_enhanced_text (win);
  g_assert_cmpstr (again, ==, stored);

  /* The topic reference: every copy of the topic, one document. */
  g_assert_false (jn_window_in_reference (win));
  jn_window_open_reference (win, jn_window_topic (win));
  g_assert_true (jn_window_in_reference (win));
  g_autofree char *ref = jn_window_enhanced_text (win);
  g_assert_true (g_str_has_prefix (ref, "# Prefix sum (reference)\n\nDSA \xc2\xb7 1 session with an enhanced copy"));
  g_assert_nonnull (strstr (ref, "### Idea\n- more [1]\n"));
  g_autoptr (GError) xerr = NULL;
  g_autofree char *ref_file = jn_window_export (win, &xerr);
  g_assert_no_error (xerr);
  g_autofree char *want_ref = g_build_filename (dir, "DSA", "Prefix sum (reference).md", NULL);
  g_assert_cmpstr (ref_file, ==, want_ref);
  g_assert_true (g_file_test (ref_file, G_FILE_TEST_EXISTS));
  jn_window_open_session (win, session); /* back to the note */
  g_assert_false (jn_window_in_reference (win));

  /* An error: said plainly, the old copy kept, and however long the
   * message, the page does not grow wider than the window. */
  fake.error = "Gemini is busy or over its quota; try again in a minute (Resource exhausted. Please try again later. "
               "Please refer to https://cloud.google.com/vertex-ai/generative-ai/docs/error-code-429 for more details.)";
  g_assert_true (jn_window_enhance (win));
  pump (300);
  /* The page (note, copy, status line) needs no more width than it has:
   * otherwise its right side would be cut off. */
  GtkWidget *page = gtk_widget_get_parent (gtk_widget_get_parent (GTK_WIDGET (e)));
  graphene_point_t right = GRAPHENE_POINT_INIT ((float) gtk_widget_get_width (page), 0), in_win;
  g_assert_true (gtk_widget_compute_point (page, GTK_WIDGET (win), &right, &in_win));
  g_assert_cmpfloat (in_win.x, <=, (float) gtk_widget_get_width (GTK_WIDGET (win)) + 0.5f);
  g_autofree char *kept = jn_db_get_enhanced (db, session, NULL, NULL);
  g_assert_cmpstr (kept, ==, stored);

  /* Sources are optional: a note with no links is enhanced too, and
   * nothing claims pages were read. */
  fake.error = NULL;
  jn_window_add_topic (win, "Two pointers");
  type (e, "- two indexes move toward each other");
  g_assert_true (jn_window_enhance (win));
  g_assert_cmpint (fake.calls, ==, 3);
  g_assert_cmpstr (fake.links, ==, "");
  g_assert_null (strstr (jn_window_status (win), "reading your sources"));
  g_assert_nonnull (strstr (jn_window_status (win), "asking the AI"));
  pump (300);
  g_autofree char *bare = jn_window_enhanced_text (win);
  g_assert_nonnull (bare);
  g_assert_true (g_str_has_prefix (bare, "# Two pointers (enhanced)\n"));
  g_assert_null (strstr (bare, "Sources:"));

  gtk_window_close (GTK_WINDOW (win));
  pump (100);
  g_remove (ref_file);
  g_autofree char *ref_dir = g_path_get_dirname (ref_file);
  g_rmdir (ref_dir);
  g_free (fake.note);
  g_free (fake.subject);
  g_free (fake.topic);
  g_free (fake.links);
  g_free (fake.style);
  g_remove (path);
  g_rmdir (dir);
}

/* ---- the study stopwatch and timer ------------------------------------------ */

typedef struct {
  gint64 now;              /* the stand-in clock, microseconds */
  gint64 studied, reports; /* "study": seconds handed over, and how often */
  int    finished;
} Clock;

static gint64
fake_now (gpointer user)
{
  return ((Clock *) user)->now;
}

static void
on_study (JnClockBar *b, gint64 seconds, gpointer user)
{
  (void) b;
  Clock *k = user;
  k->studied += seconds;
  k->reports++;
}

static void
on_finished (JnClockBar *b, gpointer user)
{
  (void) b;
  ((Clock *) user)->finished++;
}

static void
at (Clock *k, JnClockBar *b, double seconds)
{
  k->now = (gint64) (seconds * G_USEC_PER_SEC);
  jn_clock_bar_tick (b);
}

/* The bar alone: time shown, study time reported once, timer's end. */
static void
test_clock_bar (void)
{
  GtkWidget *w = gtk_window_new ();
  JnClockBar *b = JN_CLOCK_BAR (jn_clock_bar_new ());
  gtk_window_set_child (GTK_WINDOW (w), GTK_WIDGET (b));
  gtk_window_present (GTK_WINDOW (w));
  Clock k = { 0 };
  jn_clock_bar_set_now_func (b, fake_now, &k);
  g_signal_connect (b, "study", G_CALLBACK (on_study), &k);
  g_signal_connect (b, "finished", G_CALLBACK (on_finished), &k);

  /* Stopwatch: counts up; a minute or more is reported while running. */
  g_assert_cmpint (jn_clock_bar_mode (b), ==, JN_CLOCK_STOPWATCH);
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "0:00");
  jn_clock_bar_toggle (b);
  g_assert_true (jn_clock_bar_running (b));
  at (&k, b, 59.9);
  g_assert_cmpint (k.reports, ==, 0);
  at (&k, b, 90.4);
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "1:30");
  g_assert_cmpint (k.studied, ==, 90);
  at (&k, b, 100);
  jn_clock_bar_toggle (b); /* pause: the rest is reported */
  g_assert_false (jn_clock_bar_running (b));
  g_assert_cmpint (k.studied, ==, 100);
  at (&k, b, 500); /* paused: nothing moves */
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "1:40");
  jn_clock_bar_flush (b);
  g_assert_cmpint (k.studied, ==, 100);
  int reports = (int) k.reports;

  /* Reset while running reports what ran. */
  jn_clock_bar_toggle (b);
  at (&k, b, 530);
  jn_clock_bar_reset (b);
  g_assert_cmpint (k.studied, ==, 130);
  g_assert_cmpint (k.reports, ==, reports + 1);
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "0:00");
  g_assert_false (jn_clock_bar_running (b));

  /* Changing to the timer while running stops and reports first. */
  jn_clock_bar_toggle (b);
  at (&k, b, 545);
  jn_clock_bar_set_mode (b, JN_CLOCK_TIMER);
  jn_clock_bar_set_minutes (b, 1);
  g_assert_cmpint (k.studied, ==, 145);
  g_assert_false (jn_clock_bar_running (b));
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "1:00");

  /* Timer: counts down, ends once at zero with all its time reported. */
  jn_clock_bar_toggle (b);
  at (&k, b, 545.5);
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "1:00");
  at (&k, b, 575);
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "0:30");
  at (&k, b, 700);
  g_assert_cmpint (k.finished, ==, 1);
  g_assert_false (jn_clock_bar_running (b));
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "0:00");
  g_assert_cmpint (k.studied, ==, 205);
  at (&k, b, 800);
  g_assert_cmpint (k.finished, ==, 1);
  g_assert_cmpint (k.studied, ==, 205);
  /* Start again: from the top. */
  jn_clock_bar_toggle (b);
  g_assert_true (jn_clock_bar_running (b));
  at (&k, b, 810);
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "0:50");
  /* The minutes cannot change under a running timer. */
  jn_clock_bar_set_minutes (b, 5);
  at (&k, b, 811);
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "0:49");
  jn_clock_bar_pause (b);
  jn_clock_bar_set_minutes (b, 5);
  g_assert_cmpstr (jn_clock_bar_text (b), ==, "5:00");
  g_assert_cmpint (k.studied, ==, 216);
  gtk_window_destroy (GTK_WINDOW (w));
}

static gint64
midnight_today (void)
{
  g_autoptr (GDateTime) n = g_date_time_new_now_local ();
  g_autoptr (GDateTime) m = g_date_time_new_local (g_date_time_get_year (n), g_date_time_get_month (n),
                                                   g_date_time_get_day_of_month (n), 0, 0, 0);
  return g_date_time_to_unix (m);
}

/* The page (note, clock, status) fits beside the sidebar (250 px) in an
 * 800-px window; any wider and its right side is cut off. */
static void
page_fits (JnWindow *win)
{
  pump (100);
  GtkWidget *page = gtk_widget_get_parent (gtk_widget_get_parent (GTK_WIDGET (jn_window_editor (win))));
  int least = 0;
  gtk_widget_measure (page, GTK_ORIENTATION_HORIZONTAL, -1, &least, NULL, NULL, NULL);
  g_assert_cmpint (least, <=, 800 - 250);
}

/* In the window: time goes to the topic it was studied on, also when the
 * topic changes with the clock running, and when Notes closes. */
static void
test_study_clock (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-clock-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  JnDb *db = jn_db_open (path, NULL);
  /* Notes' own look (its buttons are roomier than GTK's), as in the app. */
  GtkCssProvider *css = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (css, "/io/github/biswas2200/Journal/Notes/notes.css");
  gtk_style_context_add_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  JnWindow *win = jn_window_new (NULL, db, dir);
  gtk_window_set_default_size (GTK_WINDOW (win), 800, 600); /* a small window */
  gtk_window_present (GTK_WINDOW (win));
  pump (100);
  JnClockBar *b = jn_window_clock_bar (win);
  Clock k = { 0 };
  jn_clock_bar_set_now_func (b, fake_now, &k);

  /* Nothing to study on yet. */
  g_assert_false (gtk_widget_is_sensitive (GTK_WIDGET (b)));
  jn_window_add_subject (win, "DSA");
  gint64 heaps = jn_window_add_topic (win, "Heaps");
  g_assert_true (gtk_widget_is_sensitive (GTK_WIDGET (b)));
  g_assert_nonnull (strstr (jn_window_studied (win), "no time"));
  page_fits (win);

  jn_clock_bar_toggle (b);
  at (&k, b, 125);
  jn_window_add_topic (win, "Graphs"); /* opens it, with the clock running */
  gint64 graphs = jn_window_topic (win);
  g_assert_cmpint (jn_db_studied (db, heaps, 0), ==, 125);
  g_assert_true (jn_clock_bar_running (b));
  at (&k, b, 155);
  jn_window_open_topic (win, heaps);
  g_assert_cmpint (jn_db_studied (db, graphs, 0), ==, 30);
  g_assert_cmpint (jn_db_studied (db, heaps, midnight_today ()), ==, 125);
  g_assert_nonnull (strstr (jn_window_studied (win), "Today 2 min"));

  /* The timer's end is said in the status line. */
  jn_clock_bar_pause (b);
  jn_clock_bar_set_minutes (b, 1);
  jn_clock_bar_set_mode (b, JN_CLOCK_TIMER);
  jn_clock_bar_toggle (b);
  at (&k, b, 300);
  g_assert_nonnull (strstr (jn_window_status (win), "Time's up"));
  page_fits (win); /* the timer shows its minutes too */
  g_assert_cmpint (jn_db_studied (db, heaps, 0), ==, 185);
  g_assert_nonnull (strstr (jn_window_studied (win), "Today 3 min"));

  /* Closing Notes keeps what ran. */
  jn_clock_bar_toggle (b);
  at (&k, b, 320);
  gtk_window_close (GTK_WINDOW (win));
  pump (100);
  db = jn_db_open (path, NULL);
  g_assert_cmpint (jn_db_studied (db, heaps, 0), ==, 205);
  jn_db_close (db);
  g_remove (path);
  g_rmdir (dir);
  gtk_style_context_remove_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css));
  g_object_unref (css);
}

/* A failing store (as on a full disk) logs "SQLite: ..." warnings; they
 * are expected here and dropped. Any other warning still fails the test. */
static gboolean other_warning;

static void
drop_sqlite_warnings (const char *domain, GLogLevelFlags level, const char *message, gpointer user)
{
  (void) user;
  if (g_str_has_prefix (message, "SQLite:"))
    return;
  other_warning = TRUE;
  g_log_default_handler (domain, level, message, NULL);
}

static char *
read_file (const char *path)
{
  char *text = NULL;
  return g_file_get_contents (path, &text, NULL, NULL) ? text : NULL;
}

/* Does the file at `path` exist and hold `needle`? */
static gboolean
file_has (const char *path, const char *needle)
{
  g_autofree char *text = read_file (path);
  return text != NULL && strstr (text, needle) != NULL;
}

static void
remove_tree (const char *path)
{
  GDir *d = g_dir_open (path, 0, NULL);
  if (d != NULL)
    {
      for (const char *n = g_dir_read_name (d); n != NULL; n = g_dir_read_name (d))
        {
          g_autofree char *child = g_build_filename (path, n, NULL);
          remove_tree (child);
        }
      g_dir_close (d);
      g_rmdir (path);
    }
  else
    g_remove (path);
}

/* A save that fails never loses the text: it goes to a rescue copy at
 * once, the status says so in plain words, Notes keeps trying, and it
 * only closes once the text is on disk somewhere. */
static void
test_save_failure (void)
{
  GLogLevelFlags fatal = g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
  guint quiet = g_log_set_handler ("journal", G_LOG_LEVEL_WARNING, drop_sqlite_warnings, NULL);
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  g_autofree char *exports = g_build_filename (dir, "exports", NULL);
  g_autofree char *unsaved = g_build_filename (exports, "Unsaved", NULL);
  JnDb *db = jn_db_open (path, NULL);
  JnWindow *win = jn_window_new (NULL, db, exports);
  gtk_window_present (GTK_WINDOW (win));
  pump (200);
  JnEditor *e = jn_window_editor (win);
  jn_window_add_subject (win, "DSA");
  jn_window_add_topic (win, "Heaps");
  jn_editor_focus (e);
  type (e, "# Heaps⏎- sift down");
  pump (1300);
  gint64 session = jn_window_session (win);
  g_assert_null (jn_window_rescue_path (win));

  /* The disk "fills up": the next save fails, the text goes to a rescue
   * copy straight away. */
  jn_db_set_read_only (db, TRUE);
  type (e, "⏎- O(log n)");
  pump (1300);
  g_assert_nonnull (strstr (jn_window_status (win), "Could not save"));
  g_assert_nonnull (strstr (jn_window_status (win), "Unsaved"));
  const char *rescue = jn_window_rescue_path (win);
  g_assert_nonnull (rescue);
  g_assert_true (g_str_has_prefix (rescue, unsaved));
  g_assert_true (file_has (rescue, "- sift down\n- O(log n)"));
  g_assert_true (file_has (rescue, "Subject: DSA"));

  /* More typing: the same rescue file, kept up to date. */
  type (e, "⏎- heapify");
  jn_window_save (win);
  g_autofree char *rescue2 = g_strdup (jn_window_rescue_path (win));
  g_assert_cmpstr (rescue2, ==, rescue);
  g_assert_true (file_has (rescue2, "- O(log n)\n- heapify"));

  /* Nowhere for a rescue copy either: Notes will not close. */
  g_autofree char *moved = g_strconcat (exports, ".away", NULL);
  g_assert_cmpint (g_rename (exports, moved), ==, 0);
  g_assert_true (g_file_set_contents (exports, "a file where the folder was", -1, NULL));
  type (e, "⏎- last");
  g_object_add_weak_pointer (G_OBJECT (win), (gpointer *) &win);
  gtk_window_close (GTK_WINDOW (win));
  pump (300);
  g_assert_nonnull (win);
  g_assert_nonnull (strstr (jn_window_status (win), "not saved"));

  /* The disk has room again: the next try saves everything, and now it
   * closes. */
  jn_db_set_read_only (db, FALSE);
  gtk_window_close (GTK_WINDOW (win));
  pump (300);
  g_assert_null (win);
  db = jn_db_open (path, NULL);
  JnSession s = { 0 };
  g_assert_true (jn_db_get_session (db, session, &s));
  g_assert_cmpstr (s.body, ==, "# Heaps\n- sift down\n- O(log n)\n- heapify\n- last");
  jn_session_clear (&s);
  jn_db_close (db);

  /* Closing while saves fail, with room for the rescue copy: it closes,
   * the text is in the copy. */
  g_remove (exports);
  g_assert_cmpint (g_rename (moved, exports), ==, 0);
  db = jn_db_open (path, NULL);
  win = jn_window_new (NULL, db, exports);
  gtk_window_present (GTK_WINDOW (win));
  pump (200);
  e = jn_window_editor (win);
  jn_window_open_session (win, session);
  jn_db_set_read_only (db, TRUE);
  jn_editor_focus (e);
  type (e, "⏎- closing now");
  g_object_add_weak_pointer (G_OBJECT (win), (gpointer *) &win);
  gtk_window_close (GTK_WINDOW (win));
  pump (300);
  g_assert_null (win);
  g_autoptr (GDir) list = g_dir_open (unsaved, 0, NULL);
  gboolean found = FALSE;
  for (const char *n = g_dir_read_name (list); n != NULL; n = g_dir_read_name (list))
    {
      g_autofree char *f = g_build_filename (unsaved, n, NULL);
      found |= file_has (f, "- last\n- closing now");
    }
  g_assert_true (found);

  remove_tree (dir);
  g_log_remove_handler ("journal", quiet);
  g_log_set_always_fatal (fatal);
  g_assert_false (other_warning);
}

/* Backups: one when Notes opens, the day's copy brought up to date when
 * it closes. */
static void
test_backups (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  g_autofree char *exports = g_build_filename (dir, "exports", NULL);
  g_autofree char *backups = g_build_filename (dir, "backups", NULL);
  JnDb *db = jn_db_open (path, NULL);
  JnWindow *win = jn_window_new (NULL, db, exports);
  jn_window_set_backup_dir (win, backups);
  g_autofree char *latest = jn_backup_latest (backups);
  g_assert_nonnull (latest);
  gtk_window_present (GTK_WINDOW (win));
  pump (200);
  JnEditor *e = jn_window_editor (win);
  jn_window_add_subject (win, "OS");
  jn_window_add_topic (win, "Paging");
  jn_editor_focus (e);
  type (e, "- page table");
  gint64 session = jn_window_session (win);
  g_object_add_weak_pointer (G_OBJECT (win), (gpointer *) &win);
  gtk_window_close (GTK_WINDOW (win));
  pump (300);
  g_assert_null (win);
  JnDb *copy = jn_db_open (latest, NULL);
  g_assert_nonnull (copy);
  JnSession s = { 0 };
  g_assert_true (jn_db_get_session (copy, session, &s));
  g_assert_cmpstr (s.body, ==, "- page table");
  jn_session_clear (&s);
  jn_db_close (copy);
  remove_tree (dir);
}

/* ---- the sidebar's highlight -------------------------------------------- */

/* A sidebar row's text: its label, or for a subject (▸ name) the last
 * label in it. */
static const char *
row_text (GtkWidget *r)
{
  GtkWidget *child = gtk_list_box_row_get_child (GTK_LIST_BOX_ROW (r));
  if (GTK_IS_BOX (child))
    child = gtk_widget_get_last_child (child);
  return GTK_IS_LABEL (child) ? gtk_label_get_text (GTK_LABEL (child)) : NULL;
}

/* The sidebar rows (subject, topic, session, reference) carrying
 * `css_class`, as their labels' text, top to bottom, joined by " | ". */
static void
collect_rows (GtkWidget *w, const char *css_class, GString *out, GtkWidget **first)
{
  if (GTK_IS_LIST_BOX_ROW (w) && gtk_widget_has_css_class (w, css_class))
    {
      if (out->len > 0)
        g_string_append (out, " | ");
      g_string_append (out, row_text (w));
      if (first != NULL && *first == NULL)
        *first = w;
    }
  for (GtkWidget *c = gtk_widget_get_first_child (w); c != NULL; c = gtk_widget_get_next_sibling (c))
    collect_rows (c, css_class, out, first);
}

static char *
rows_with (JnWindow *win, const char *css_class, GtkWidget **first)
{
  GString *out = g_string_new (NULL);
  if (first != NULL)
    *first = NULL;
  collect_rows (GTK_WIDGET (win), css_class, out, first);
  return g_string_free (out, FALSE);
}

/* The sidebar row whose label reads `text`. */
static GtkWidget *
find_row (GtkWidget *w, const char *text)
{
  if (GTK_IS_LIST_BOX_ROW (w) && g_strcmp0 (row_text (w), text) == 0)
    return w;
  for (GtkWidget *c = gtk_widget_get_first_child (w); c != NULL; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *found = find_row (c, text);
      if (found != NULL)
        return found;
    }
  return NULL;
}

/* A click on a sidebar row, as GTK delivers it. */
static void
click_row (JnWindow *win, const char *text)
{
  GtkWidget *r = find_row (GTK_WIDGET (win), text);
  g_assert_nonnull (r);
  g_signal_emit_by_name (gtk_widget_get_parent (r), "row-activated", r);
  pump (50);
}

/* The colour 6 px into `w` (past the 2 px accent, before the text),
 * halfway down, as GTK draws it with Notes' styles: the row drawn on
 * its own, so no window offsets come into it. */
static void
colour_in (JnWindow *win, GtkWidget *w, guchar rgba[4])
{
  /* Laid out and drawn after the last change: up to 2 s on a slow
   * (sanitizer) build. */
  for (int tries = 0; tries < 100 && gtk_widget_get_width (w) <= 6; tries++)
    pump (20);
  pump (50);
  int width = gtk_widget_get_width (w), height = gtk_widget_get_height (w);
  g_assert_cmpint (width, >, 6);
  g_assert_cmpint (height, >, 0);
  GdkPaintable *paintable = gtk_widget_paintable_new (w);
  GskRenderNode *node = NULL;
  /* Nothing to draw until the window has drawn its first frame. */
  for (int tries = 0; node == NULL && tries < 50; tries++)
    {
      GtkSnapshot *snap = gtk_snapshot_new ();
      gdk_paintable_snapshot (paintable, snap, width, height);
      node = gtk_snapshot_free_to_node (snap);
      if (node == NULL)
        pump (20);
    }
  g_assert_nonnull (node);
  GskRenderer *renderer = gtk_native_get_renderer (GTK_NATIVE (win));
  GdkTexture *tex = gsk_renderer_render_texture (renderer, node, &GRAPHENE_RECT_INIT (0, 0, width, height));
  gsize stride = (gsize) width * 4;
  guchar *data = g_malloc (stride * (gsize) height);
  gdk_texture_download (tex, data, stride); /* B, G, R, A per pixel */
  const guchar *p = data + (gsize) (height / 2) * stride + 6 * 4;
  rgba[0] = p[2];
  rgba[1] = p[1];
  rgba[2] = p[0];
  rgba[3] = p[3];
  g_free (data);
  g_object_unref (tex);
  gsk_render_node_unref (node);
  g_object_unref (paintable);
}

/* Opaque and within a few steps of #RRGGBB. */
static gboolean
near (const guchar rgba[4], guint32 want)
{
  int r = (int) (want >> 16 & 0xff), g = (int) (want >> 8 & 0xff), b = (int) (want & 0xff);
  return rgba[3] == 0xff && ABS (rgba[0] - r) <= 6 && ABS (rgba[1] - g) <= 6 && ABS (rgba[2] - b) <= 6;
}

/* Exactly one row is highlighted: the one clicked last, so a subject
 * when it was picked (or nothing is open), else what is on the page (a
 * session, "new session", the topic reference). The page's topic and
 * subject are marked open. And the highlight shows on screen with
 * Notes' own styles. */
static void
test_sidebar_highlight (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  JnDb *db = jn_db_open (path, NULL);
  GtkCssProvider *css = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (css, "/io/github/biswas2200/Journal/Notes/notes.css");
  gtk_style_context_add_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  JnWindow *win = jn_window_new (NULL, db, dir);
  gtk_window_set_default_size (GTK_WINDOW (win), 900, 600);
  gtk_window_present (GTK_WINDOW (win));
  pump (100);
  JnEditor *e = jn_window_editor (win);

  static const struct { const char *step, *current, *open; } want[] = {
    { "a subject, nothing open",  "DSA",         "" },
    { "a topic, before typing",   "new session", "DSA | Heaps" },
    { "after the first keystroke", NULL,         "DSA | Heaps" }, /* the session's time */
    { "another topic clicked",    "new session", "DSA | Tries" },
    { "the first topic again",    "new session", "DSA | Heaps" },
    { "its session clicked",      NULL,          "DSA | Heaps" },
    { "the subject clicked",      "DSA",         "Heaps" }, /* picked for + Topic; the page stays */
  };
  JrCases c = { "sidebar highlight", 0, 0 };
  for (gsize i = 0; i < G_N_ELEMENTS (want); i++)
    {
      switch (i)
        {
        case 0: jn_window_add_subject (win, "DSA"); break;
        case 1: jn_window_add_topic (win, "Tries"); jn_window_add_topic (win, "Heaps"); break;
        case 2: jn_editor_focus (e); type (e, "- sift down"); pump (1300); break;
        case 3: click_row (win, "Tries"); break;
        case 4: click_row (win, "Heaps"); break;
        case 5:
          {
            g_autofree char *spans = rows_with (win, "session-row", NULL);
            g_auto (GStrv) each = g_strsplit (spans, " | ", -1);
            click_row (win, each[0]); /* newest first: the one typed in */
            break;
          }
        default: click_row (win, "DSA"); break;
        }
      GtkWidget *row = NULL;
      g_autofree char *current = rows_with (win, "current", &row);
      g_autofree char *open = rows_with (win, "open", NULL);
      gboolean one = row != NULL && strstr (current, " | ") == NULL;
      gboolean right = want[i].current != NULL ? g_strcmp0 (current, want[i].current) == 0
                                               : gtk_widget_has_css_class (row, "session-row");
      jr_case (&c, want[i].step, one && right && g_strcmp0 (open, want[i].open) == 0,
               "Expected current \"%s\" open \"%s\"  Got current \"%s\" open \"%s\"",
               want[i].current ? want[i].current : "<the session>", want[i].open, current, open);
      if (row != NULL)
        {
          guchar rgba[4];
          colour_in (win, row, rgba);
          jr_case (&c, "the highlight shows", near (rgba, 0x1C2633), "%s: Expected #1C2633  Got #%02X%02X%02X%02X",
                   want[i].step, rgba[0], rgba[1], rgba[2], rgba[3]);
        }
    }
  /* A row that is not current draws nothing: the sidebar shows through. */
  GtkWidget *tries = find_row (GTK_WIDGET (win), "Tries");
  guchar rgba[4];
  colour_in (win, tries, rgba);
  jr_case (&c, "other rows plain", rgba[3] == 0, "Expected transparent  Got #%02X%02X%02X%02X", rgba[0], rgba[1],
           rgba[2], rgba[3]);
  jr_cases_done (&c);

  gtk_window_destroy (GTK_WINDOW (win));
  pump (50);
  gtk_style_context_remove_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css));
  g_object_unref (css);
  remove_tree (dir);
}

/* All the sidebar's rows, top to bottom, " | " between; a subject as
 * "▸ name" or "▾ name". */
static void
collect_all (GtkWidget *w, GString *out)
{
  if (GTK_IS_LIST_BOX_ROW (w))
    {
      if (out->len > 0)
        g_string_append (out, " | ");
      GtkWidget *child = gtk_list_box_row_get_child (GTK_LIST_BOX_ROW (w));
      if (GTK_IS_BOX (child))
        g_string_append_printf (out, "%s ", gtk_label_get_text (GTK_LABEL (gtk_widget_get_first_child (child))));
      g_string_append (out, row_text (w));
      return;
    }
  for (GtkWidget *c = gtk_widget_get_first_child (w); c != NULL; c = gtk_widget_get_next_sibling (c))
    collect_all (c, out);
}

static char *
sidebar (JnWindow *win)
{
  GString *out = g_string_new (NULL);
  collect_all (GTK_WIDGET (win), out);
  return g_string_free (out, FALSE);
}

/* One subject open at a time (the one picked, or the open topic's):
 * only its topics are listed, so thousands of topics stay quick. */
static void
test_sidebar_folds (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  JnDb *db = jn_db_open (path, NULL);
  gint64 dsa = jn_db_add_subject (db, "DSA");
  gint64 os = jn_db_add_subject (db, "OS");
  jn_db_add_topic (db, dsa, "Heaps");
  jn_db_add_topic (db, dsa, "Tries");
  gint64 paging = jn_db_add_topic (db, os, "Paging");
  JnWindow *win = jn_window_new (NULL, db, dir);
  gtk_window_present (GTK_WINDOW (win));
  pump (100);

  static const struct { const char *step, *want; } t[] = {
    { "nothing open",           "\u25b8 DSA | \u25b8 OS" },
    { "a subject clicked",      "\u25be DSA | Heaps | Tries | \u25b8 OS" },
    { "another subject",        "\u25b8 DSA | \u25be OS | Paging" },
    { "a topic opened",         "\u25b8 DSA | \u25be OS | Paging | new session" },
    { "the first subject again", "\u25be DSA | Heaps | Tries | \u25b8 OS" },
  };
  JrCases c = { "sidebar folds", 0, 0 };
  for (gsize i = 0; i < G_N_ELEMENTS (t); i++)
    {
      switch (i)
        {
        case 1: click_row (win, "DSA"); break;
        case 2: click_row (win, "OS"); break;
        case 3: jn_window_open_topic (win, paging); break;
        case 4: click_row (win, "DSA"); break;
        default: break;
        }
      g_autofree char *got = sidebar (win);
      jr_case (&c, t[i].step, g_strcmp0 (got, t[i].want) == 0, "Expected \"%s\"  Got \"%s\"", t[i].want, got);
    }
  jr_cases_done (&c);
  gtk_window_destroy (GTK_WINDOW (win));
  pump (50);
  remove_tree (dir);
}

/* ---- Google Drive, with a stand-in for Google ---------------------------------- */

/* Answers like the real client (later, from the main loop) and records
 * what it was asked to back up. */
typedef struct {
  JnBackup  base;
  gboolean  signed_in;
  char     *fail_topic;   /* this topic does not verify */
  char     *shared_topic; /* this topic is shared */
  gboolean  expired;      /* the whole run: sign-in expired */
  GString  *asked;        /* "name|doc|folder|root" per item, ";" between */
  char     *last_markdown;
  int       runs;
  guint     step_ms;      /* results come this far apart (a slow Drive) */
  gboolean  sign_in_waits; /* you have not finished on Google's page yet */
  struct FakeReply *pending; /* that sign-in */
} FakeDrive;

typedef struct FakeReply {
  FakeDrive     *f;
  GSource       *watch;   /* a waiting sign-in's cancellable */
  JnDriveAnswer  a;
  gsize          sent;    /* results handed to `each` so far */
  JnBackupEach   each;
  JnBackupDone   done;
  gpointer       user;
  JnSignInDone   signed_done;
  GCancellable  *cancel;
} FakeReply;

static int fake_quiet_ends; /* sign-ins that ended quietly (stopped) */

static gboolean fake_can (JnBackup *b) { (void) b; return TRUE; }
static gboolean fake_signed (JnBackup *b) { return ((FakeDrive *) b)->signed_in; }

static gboolean
fake_sign_in_idle (gpointer data)
{
  FakeReply *r = data;
  r->f->signed_in = TRUE;
  r->signed_done (TRUE, NULL, r->user);
  g_free (r);
  return G_SOURCE_REMOVE;
}

/* Ends the waiting sign-in as the real client does: signed in, or
 * stopped (quietly: ok FALSE, no error). */
static void
fake_sign_in_end (FakeDrive *f, gboolean ok)
{
  FakeReply *r = f->pending;
  if (r == NULL)
    return;
  f->pending = NULL;
  if (r->watch != NULL)
    {
      g_source_destroy (r->watch);
      g_source_unref (r->watch);
    }
  f->signed_in = f->signed_in || ok;
  fake_quiet_ends += !ok;
  r->signed_done (ok, NULL, r->user);
  g_free (r);
}

static gboolean
fake_sign_in_cancelled (GCancellable *cancel, gpointer data)
{
  (void) cancel;
  FakeDrive *f = data;
  g_clear_pointer (&f->pending->watch, g_source_unref); /* this source ends now */
  fake_sign_in_end (f, FALSE);
  return G_SOURCE_REMOVE;
}

static void
fake_sign_in (JnBackup *b, GCancellable *cancel, JnSignInDone done, gpointer user)
{
  FakeDrive *f = (FakeDrive *) b;
  fake_sign_in_end (f, FALSE); /* one at a time */
  FakeReply *r = g_new0 (FakeReply, 1);
  r->f = f;
  r->signed_done = done;
  r->user = user;
  if (!f->sign_in_waits)
    {
      g_idle_add (fake_sign_in_idle, r);
      return;
    }
  f->pending = r;
  if (cancel != NULL)
    {
      r->watch = g_cancellable_source_new (cancel);
      g_source_set_callback (r->watch, G_SOURCE_FUNC (fake_sign_in_cancelled), f, NULL);
      g_source_attach (r->watch, NULL);
    }
}

static void fake_sign_out (JnBackup *b) { ((FakeDrive *) b)->signed_in = FALSE; }

/* One result per step, as the real helper reports them; then the end. A
 * cancel stops it where it is, as killing the helper would. */
static gboolean
fake_run_step (gpointer data)
{
  FakeReply *r = data;
  gboolean stopped = g_cancellable_is_cancelled (r->cancel);
  if (!stopped && r->sent < r->a.n_results)
    {
      r->each (&r->a.results[r->sent], r->a.root, r->user);
      r->sent++;
      return G_SOURCE_CONTINUE;
    }
  for (gsize i = r->sent; i < r->a.n_results; i++)
    jn_drive_result_clear (&r->a.results[i]);
  r->a.n_results = r->sent;
  if (stopped)
    {
      g_free (r->a.error);
      r->a.error = g_strdup ("Stopped. The topics already done are kept.");
    }
  r->done (&r->a, NULL, r->user);
  jn_drive_answer_clear (&r->a);
  g_object_unref (r->cancel);
  g_free (r);
  return G_SOURCE_REMOVE;
}

static void
fake_run (JnBackup *b, const char *root, const JnDriveItem *items, gsize n, GCancellable *cancel, JnBackupEach each,
          JnBackupDone done, gpointer user)
{
  FakeDrive *f = (FakeDrive *) b;
  f->runs++;
  g_string_truncate (f->asked, 0);
  FakeReply *r = g_new0 (FakeReply, 1);
  r->f = f;
  r->each = each;
  r->done = done;
  r->user = user;
  r->cancel = cancel != NULL ? g_object_ref (cancel) : g_cancellable_new ();
  r->a.root = g_strdup ("root-1");
  r->a.results = g_new0 (JnDriveResult, MAX (n, 1));
  if (f->expired)
    r->a.error = g_strdup ("Google did not accept the sign-in. Sign in to Google again in Notes.");
  for (gsize i = 0; i < n && !f->expired; i++)
    {
      g_string_append_printf (f->asked, "%s%s|%s|%s|%s", i > 0 ? ";" : "", items[i].name,
                              items[i].doc ? items[i].doc : "-", items[i].folder ? items[i].folder : "-",
                              root ? root : "-");
      g_free (f->last_markdown);
      f->last_markdown = g_strdup (items[i].markdown);
      JnDriveResult *res = &r->a.results[r->a.n_results++];
      res->topic = items[i].topic;
      res->doc = g_strdup_printf ("doc-%" G_GINT64_FORMAT, items[i].topic);
      res->folder = g_strdup_printf ("fold-%s", items[i].subject);
      res->link = g_strdup_printf ("https://docs.google.com/document/d/doc-%" G_GINT64_FORMAT, items[i].topic);
      gboolean fails = g_strcmp0 (items[i].name, f->fail_topic) == 0;
      res->verified = !fails;
      res->error = fails ? g_strdup ("The Doc on Google Drive did not read back as the same text.") : NULL;
      res->shared = g_strcmp0 (items[i].name, f->shared_topic) == 0;
    }
  if (f->step_ms > 0)
    g_timeout_add (f->step_ms, fake_run_step, r);
  else
    g_idle_add (fake_run_step, r);
}

static void
fake_drive_free (JnBackup *b)
{
  FakeDrive *f = (FakeDrive *) b;
  fake_sign_in_end (f, FALSE); /* as the real one: stopped, quietly */
  g_string_free (f->asked, TRUE);
  g_free (f->last_markdown);
  /* fail_topic / shared_topic point at literals */
  g_free (f);
}

static FakeDrive *
fake_drive_new (void)
{
  FakeDrive *f = g_new0 (FakeDrive, 1);
  f->base = (JnBackup){ fake_can, fake_signed, fake_sign_in, fake_sign_out, fake_run, fake_drive_free };
  f->asked = g_string_new (NULL);
  return f;
}

static void
wait_backup (JnWindow *win)
{
  gint64 until = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  while (jn_window_is_backing_up (win) && g_get_monotonic_time () < until)
    g_main_context_iteration (NULL, TRUE);
  pump (20);
}

static void
test_drive (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  JnDb *db = jn_db_open (path, NULL);
  JnWindow *win = jn_window_new (NULL, db, dir);
  FakeDrive *f = fake_drive_new ();
  jn_window_set_drive (win, &f->base);
  gtk_window_present (GTK_WINDOW (win));
  pump (100);
  JnEditor *e = jn_window_editor (win);
  jn_window_add_subject (win, "DSA");
  gint64 tries = jn_window_add_topic (win, "Tries");
  gint64 heaps = jn_window_add_topic (win, "Heaps");
  jn_editor_focus (e);
  type (e, "- sift down");
  jn_window_save (win);
  JrCases c = { "drive", 0, 0 };

  /* Not signed in: no state, no marks, nothing runs. */
  g_autofree char *due0 = rows_with (win, "due", NULL);
  jr_case (&c, "signed out: quiet", g_strcmp0 (jn_window_backup_state (win), "") == 0 && *due0 == '\0' &&
           !jn_window_backup_all (win), "state \"%s\" due \"%s\"", jn_window_backup_state (win), due0);

  /* Sign in: every topic is due. */
  jn_window_drive_sign_in (win);
  pump (50);
  g_autofree char *due1 = rows_with (win, "due", NULL);
  jr_case (&c, "signed in: all due", g_strcmp0 (jn_window_backup_state (win), "Not backed up yet") == 0 &&
           g_strcmp0 (due1, "Heaps | Tries") == 0, "state \"%s\" due \"%s\"", jn_window_backup_state (win), due1);

  /* This topic: sent as Export .md writes it; then backed up. */
  jr_case (&c, "back up this topic starts", jn_window_backup_topic (win) && jn_window_is_backing_up (win), "no");
  wait_backup (win);
  g_autofree char *md = jn_export_topic (db, heaps);
  g_autofree char *due2 = rows_with (win, "due", NULL);
  jr_case (&c, "this topic backed up", g_str_has_prefix (jn_window_backup_state (win), "Backed up ") &&
           g_strcmp0 (f->asked->str, "Heaps|-|-|-") == 0 && g_strcmp0 (f->last_markdown, md) == 0 &&
           g_strcmp0 (due2, "Tries") == 0, "state \"%s\" asked %s due %s", jn_window_backup_state (win),
           f->asked->str, due2);

  /* An edit: changed since. */
  type (e, "\u23CE- O(log n)");
  jn_window_save (win);
  g_autofree char *due3 = rows_with (win, "due", NULL);
  jr_case (&c, "changed since", g_str_has_prefix (jn_window_backup_state (win), "Changed since the last backup (") &&
           g_strcmp0 (due3, "Heaps | Tries") == 0, "state \"%s\" due %s", jn_window_backup_state (win), due3);

  /* Everything due: its Doc, the subject's folder, the Notes folder. */
  jr_case (&c, "back up everything starts", jn_window_backup_all (win), "no");
  wait_backup (win);
  g_autofree char *due4 = rows_with (win, "due", NULL);
  jr_case (&c, "everything due, with what is known",
           g_strcmp0 (f->asked->str, "Heaps|doc-2|fold-DSA|root-1;Tries|-|fold-DSA|root-1") == 0 && *due4 == '\0' &&
           strstr (jn_window_status (win), "Backed up 2 topics") != NULL, "asked %s due \"%s\" status %s",
           f->asked->str, due4, jn_window_status (win));
  int runs = f->runs;
  jr_case (&c, "nothing due: nothing runs", !jn_window_backup_all (win) && f->runs == runs &&
           strstr (jn_window_status (win), "already backed up") != NULL, "status %s", jn_window_status (win));

  /* One topic does not read back the same: it stays due, its Doc kept. */
  f->fail_topic = "Tries";
  jn_window_open_topic (win, tries);
  type (e, "- a trie");
  jn_window_save (win);
  jn_window_backup_all (win);
  wait_backup (win);
  g_autofree char *due5 = rows_with (win, "due", NULL);
  jr_case (&c, "not verified: stays due", g_strcmp0 (due5, "Tries") == 0 &&
           strstr (jn_window_status (win), "1 of 1 topics were not backed up") != NULL, "due %s status %s", due5,
           jn_window_status (win));
  f->fail_topic = NULL;
  jn_window_backup_all (win);
  wait_backup (win);
  jr_case (&c, "tried again on the same Doc", g_strcmp0 (f->asked->str, "Tries|doc-1|fold-DSA|root-1") == 0,
           "asked %s", f->asked->str);

  /* Someone else can open one: said plainly. */
  f->shared_topic = "Tries";
  type (e, "\u23CE- b");
  jn_window_backup_topic (win);
  wait_backup (win);
  jr_case (&c, "a shared Doc is pointed out", strstr (jn_window_status (win), "someone besides you") != NULL,
           "status %s", jn_window_status (win));
  f->shared_topic = NULL;

  /* The sign-in expired: said, nothing recorded. */
  f->expired = TRUE;
  type (e, "\u23CE- c");
  jn_window_backup_topic (win);
  wait_backup (win);
  jr_case (&c, "expired sign-in said", strstr (jn_window_status (win), "Sign in") != NULL &&
           jn_db_drive_mark (db, tries) == JN_DRIVE_CHANGED, "status %s", jn_window_status (win));
  f->expired = FALSE;

  /* Closing with a change: it hides, backs up, then closes. */
  type (e, "\u23CE- d");
  g_object_add_weak_pointer (G_OBJECT (win), (gpointer *) &win);
  gtk_window_close (GTK_WINDOW (win));
  gboolean hidden = win != NULL && !gtk_widget_get_visible (GTK_WIDGET (win));
  gint64 until = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  while (win != NULL && g_get_monotonic_time () < until)
    g_main_context_iteration (NULL, TRUE);
  db = jn_db_open (path, NULL);
  jr_case (&c, "closing backs up first", hidden && win == NULL && jn_db_drive_mark (db, tries) == JN_DRIVE_DONE,
           "hidden=%d closed=%d", hidden, win == NULL);

  /* Nothing changed: it closes at once. */
  f = fake_drive_new ();
  f->signed_in = TRUE;
  win = jn_window_new (NULL, db, dir);
  jn_window_set_drive (win, &f->base);
  gtk_window_present (GTK_WINDOW (win));
  pump (50);
  g_object_add_weak_pointer (G_OBJECT (win), (gpointer *) &win);
  gtk_window_close (GTK_WINDOW (win));
  pump (50);
  jr_case (&c, "nothing changed: closes at once", win == NULL, "still open");

  /* A slow Drive and a short limit: closing stops the backup half-way,
   * keeps what was done, and the rest stays due for the next time. */
  {
    JnDb *d = jn_db_open (path, NULL);
    gint64 dsa2 = jn_db_add_subject (d, "OS");
    for (int i = 0; i < 6; i++)
      {
        g_autofree char *name = g_strdup_printf ("Paging %d", i);
        gint64 t = jn_db_add_topic (d, dsa2, name);
        jn_db_add_study (d, t, 100, 60); /* changed: due */
      }
    jn_db_close (d);
  }
  f = fake_drive_new ();
  f->signed_in = TRUE;
  f->step_ms = 150;
  win = jn_window_new (NULL, jn_db_open (path, NULL), dir);
  jn_window_set_drive (win, &f->base);
  jn_window_set_close_limit (win, 400);
  gtk_window_present (GTK_WINDOW (win));
  pump (50);
  g_object_add_weak_pointer (G_OBJECT (win), (gpointer *) &win);
  gtk_window_close (GTK_WINDOW (win));
  until = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  while (win != NULL && g_get_monotonic_time () < until)
    g_main_context_iteration (NULL, TRUE);
  db = jn_db_open (path, NULL);
  int kept = 0, due = 0;
  for (gint64 t = 1; t <= 20; t++)
    {
      g_autofree char *sn = NULL, *tn = NULL;
      gint64 s = 0;
      if (!jn_db_get_topic (db, t, &s, &sn, &tn) || !g_str_has_prefix (tn, "Paging"))
        continue;
      if (jn_db_drive_mark (db, t) == JN_DRIVE_DONE)
        kept++;
      else
        due++;
    }
  jr_case (&c, "cut off at closing: done kept, rest due", win == NULL && kept >= 1 && due >= 1 && kept + due == 6,
           "closed=%d kept=%d due=%d", win == NULL, kept, due);
  jn_db_close (db);

  jr_cases_done (&c);
  remove_tree (dir);
}

/* Signing in: waiting for you on Google's page is shown; clicking again
 * starts over quietly; finishing signs in; closing the window while it
 * waits ends the sign-in quietly and frees everything. */
static void
test_drive_sign_in (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  JnWindow *win = jn_window_new (NULL, jn_db_open (path, NULL), dir);
  FakeDrive *f = fake_drive_new ();
  f->sign_in_waits = TRUE;
  jn_window_set_drive (win, &f->base);
  gtk_window_present (GTK_WINDOW (win));
  pump (50);
  JrCases c = { "drive sign-in", 0, 0 };

  jn_window_drive_sign_in (win);
  pump (20);
  jr_case (&c, "waiting: said in the menu", jn_window_is_signing_in (win) &&
           g_str_has_prefix (jn_window_drive_line (win), "Finish signing in") &&
           g_str_has_prefix (jn_window_status (win), "Opening Google"), "signing=%d line \"%s\" status \"%s\"",
           jn_window_is_signing_in (win), jn_window_drive_line (win), jn_window_status (win));

  int quiet = fake_quiet_ends;
  jn_window_drive_sign_in (win);
  pump (20);
  jr_case (&c, "clicked again: starts over quietly", jn_window_is_signing_in (win) && fake_quiet_ends == quiet + 1 &&
           g_str_has_prefix (jn_window_status (win), "Opening Google"), "signing=%d quiet ends %d status \"%s\"",
           jn_window_is_signing_in (win), fake_quiet_ends - quiet, jn_window_status (win));

  fake_sign_in_end (f, TRUE);
  pump (20);
  jr_case (&c, "finished: signed in", !jn_window_is_signing_in (win) &&
           g_str_has_prefix (jn_window_status (win), "Signed in to Google Drive") &&
           g_str_has_prefix (jn_window_drive_line (win), "Signed in"), "signing=%d status \"%s\" line \"%s\"",
           jn_window_is_signing_in (win), jn_window_status (win), jn_window_drive_line (win));

  jn_window_drive_sign_out (win);
  jn_window_drive_sign_in (win);
  pump (20);
  quiet = fake_quiet_ends;
  g_object_add_weak_pointer (G_OBJECT (win), (gpointer *) &win);
  gtk_window_close (GTK_WINDOW (win));
  pump (50);
  jr_case (&c, "closed while waiting: ended quietly, window gone", win == NULL && fake_quiet_ends == quiet + 1,
           "closed=%d quiet ends %d", win == NULL, fake_quiet_ends - quiet);
  jr_cases_done (&c);
  remove_tree (dir);
}

/* Closing Notes while an Enhance is still out (the AI answers only after
 * the program has ended): the study time so far and the day's backup
 * are still written as the window closes. */
static void
test_close_while_enhancing (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-close-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  g_autofree char *backups = g_build_filename (dir, "backups", NULL);
  JnDb *db = jn_db_open (path, NULL);
  jn_db_set_setting (db, "ai_consent", "yes");
  JnWindow *win = jn_window_new (NULL, db, dir);
  jn_window_set_backup_dir (win, backups);
  Fake fake = FAKE_AI ("## Idea");
  fake.hold = TRUE;
  jn_window_set_enhancer (win, &fake.base);
  gtk_window_present (GTK_WINDOW (win));
  pump (100);
  JnClockBar *b = jn_window_clock_bar (win);
  Clock k = { 0 };
  jn_clock_bar_set_now_func (b, fake_now, &k);
  jn_window_add_subject (win, "DSA");
  gint64 heaps = jn_window_add_topic (win, "Heaps");
  JnEditor *e = jn_window_editor (win);
  jn_editor_focus (e);
  type (e, "- sift down");
  gint64 session = jn_window_session (win);
  jn_clock_bar_toggle (b);
  at (&k, b, 40); /* under a minute: not reported yet */
  JrCases c = { "close while enhancing", 0, 0 };
  jr_case (&c, "enhancing", jn_window_enhance (win) && fake.held != NULL, "not started");

  g_object_add_weak_pointer (G_OBJECT (win), (gpointer *) &win);
  gtk_window_close (GTK_WINDOW (win));
  pump (100);
  JnDb *look = jn_db_open (path, NULL);
  gint64 studied = jn_db_studied (look, heaps, 0);
  jn_db_close (look);
  g_autofree char *latest = jn_backup_latest (backups);
  JnDb *copy = latest != NULL ? jn_db_open (latest, NULL) : NULL;
  JnSession s = { 0 };
  gboolean in_copy = copy != NULL && jn_db_get_session (copy, session, &s) && g_strcmp0 (s.body, "- sift down") == 0;
  jn_session_clear (&s);
  g_clear_pointer (&copy, jn_db_close);
  jr_case (&c, "study time written at close", studied == 40, "Expected 40 s  Got %" G_GINT64_FORMAT, studied);
  jr_case (&c, "the day's backup made at close", in_copy, "latest backup %s", latest);

  /* The answer comes after all: the window goes, nothing breaks. */
  if (fake.held != NULL)
    fake_answer (fake.held);
  pump (50);
  jr_case (&c, "the late answer: window gone", win == NULL, "still alive");
  g_free (fake.note);
  g_free (fake.subject);
  g_free (fake.topic);
  g_free (fake.links);
  g_free (fake.style);
  jr_cases_done (&c);
  remove_tree (dir);
}

/* ---- reporting a problem -------------------------------------------------- */

static char *opened_uri;
static gboolean opener_fails;

static gboolean
record_open (const char *uri, gpointer user, GError **error)
{
  (void) user;
  g_free (opened_uri);
  opened_uri = g_strdup (uri);
  if (opener_fails)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "No application is registered as handling this file");
      return FALSE;
    }
  return TRUE;
}

static void
on_clipboard_text (GObject *src, GAsyncResult *res, gpointer data)
{
  char **out = data;
  *out = gdk_clipboard_read_text_finish (GDK_CLIPBOARD (src), res, NULL);
  if (*out == NULL)
    *out = g_strdup ("");
}

/* "⚑ Report": each menu item opens its GitHub form with the version, the
 * system and "[Notes]" filled in; with no browser, the address is on the
 * clipboard and a dialog says so. */
static void
test_report (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  JnWindow *win = jn_window_new (NULL, jn_db_open (path, NULL), dir);
  gtk_window_present (GTK_WINDOW (win));
  pump (50);
  GtkWidget *button = jn_window_report_button (win);
  jr_report_button_set_opener (button, record_open, NULL);
  GtkWidget *menu = GTK_WIDGET (gtk_menu_button_get_popover (GTK_MENU_BUTTON (button)));
  JrCases c = { "report", 0, 0 };
  static const struct { const char *item, *form; } cases[] = {
    { "Something is broken", "template=bug_report.yml" },
    { "Something looks wrong", "template=ui_bug.yml" },
    { "An idea or improvement", "template=improvement.yml" },
  };
  for (gsize i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_clear_pointer (&opened_uri, g_free);
      GtkWidget *item = find_button (menu, cases[i].item);
      if (item != NULL)
        g_signal_emit_by_name (item, "clicked");
      pump (10);
      gboolean ok = opened_uri != NULL && g_str_has_prefix (opened_uri, JR_REPORT_REPO "/issues/new?") &&
                    strstr (opened_uri, cases[i].form) != NULL && strstr (opened_uri, "title=%5BNotes%5D%20") != NULL &&
                    strstr (opened_uri, "version=" JR_VERSION) != NULL && strstr (opened_uri, "GTK%20") != NULL;
      jr_case (&c, cases[i].item, ok, "Got %s", opened_uri);
    }

  opener_fails = TRUE;
  g_clear_pointer (&opened_uri, g_free);
  gboolean ok = jr_report_button_choose (button, JR_REPORT_BUG);
  g_autofree char *pasted = NULL;
  gdk_clipboard_read_text_async (gtk_widget_get_clipboard (button), NULL, on_clipboard_text, &pasted);
  gint64 until = g_get_monotonic_time () + 2 * G_USEC_PER_SEC;
  while (pasted == NULL && g_get_monotonic_time () < until)
    g_main_context_iteration (NULL, FALSE);
  jr_case (&c, "no browser: the address on the clipboard", !ok && g_strcmp0 (pasted, opened_uri) == 0,
           "ok=%d clipboard %s", ok, pasted);
  opener_fails = FALSE;
  close_other_windows (GTK_WINDOW (win)); /* the dialog */
  pump (20);
  g_clear_pointer (&opened_uri, g_free);
  jr_cases_done (&c);
  gtk_window_destroy (GTK_WINDOW (win));
  pump (20);
  remove_tree (dir);
}

/* ---- an API key for Enhance ----------------------------------------------- */

#define KEY "AQ.MadeUpForTests-0000000000000000000000"

static gboolean
record_launch (const char *uri, GError **error)
{
  return record_open (uri, NULL, error);
}

static GtkWidget *
find_type (GtkWidget *root, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE (root, type))
    return root;
  for (GtkWidget *c = gtk_widget_get_first_child (root); c != NULL; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *f = find_type (c, type);
      if (f != NULL)
        return f;
    }
  return NULL;
}

/* A label under `root` holding `text`. */
static gboolean
says (GtkWidget *root, const char *text)
{
  if (GTK_IS_LABEL (root) && strstr (gtk_label_get_text (GTK_LABEL (root)), text) != NULL)
    return TRUE;
  for (GtkWidget *c = gtk_widget_get_first_child (root); c != NULL; c = gtk_widget_get_next_sibling (c))
    if (says (c, text))
      return TRUE;
  return FALSE;
}

/* The question on top of `win`, or NULL. */
static GtkWidget *
question (JnWindow *win)
{
  GtkWidget *found = NULL;
  GList *all = gtk_window_list_toplevels ();
  for (GList *l = all; l != NULL; l = l->next)
    if (l->data != win && gtk_widget_get_visible (l->data))
      found = l->data;
  g_list_free (all);
  return found;
}

static gboolean
click (GtkWidget *root, const char *label)
{
  GtkWidget *b = find_button (root, label);
  if (b == NULL || !gtk_widget_get_visible (b))
    return FALSE;
  g_signal_emit_by_name (b, "clicked");
  pump (100);
  return TRUE;
}

/* The ▾ menu beside Enhance: says how Gemini is reached, keeps and
 * forgets a key, and opens by itself when nothing is set up. A key's
 * terms are not the sign-in's, so agreeing to one is not agreeing to the
 * other. */
static void
ai_key_cases (JrCases *c, JnWindow *win, Fake *fake, GtkWidget *entry)
{
  JnDb *db = jn_window_db (win);
  GtkWidget *menu = jn_window_ai_menu (win);
  /* Nothing set up: Enhance opens the menu instead of failing. */
  gboolean started = jn_window_enhance (win);
  pump (100);
  jr_case (c, "nothing set up: the menu opens, nothing is sent", !started && gtk_widget_get_visible (menu) &&
           fake->calls == 0 && question (win) == NULL, "started %d, open %d, calls %d", started,
           gtk_widget_get_visible (menu), fake->calls);
  jr_case (c, "it says both ways", strstr (jn_window_ai_line (win), "API key") != NULL &&
           strstr (jn_window_ai_line (win), "gcloud") != NULL, "Got %s", jn_window_ai_line (win));
  GtkWidget *forget = find_button (menu, "Forget the key");
  jr_case (c, "nothing to forget yet", forget != NULL && !gtk_widget_get_visible (forget), "Expected it hidden");

  g_clear_pointer (&opened_uri, g_free);
  click (menu, "Get a key from Google\xe2\x80\xa6");
  jr_case (c, "Google's page for keys", g_strcmp0 (opened_uri, "https://aistudio.google.com/apikey") == 0, "Got %s",
           opened_uri);
  opener_fails = TRUE;
  click (menu, "Get a key from Google\xe2\x80\xa6");
  opener_fails = FALSE;
  jr_case (c, "no browser: the address is said", strstr (jn_window_ai_line (win), "https://aistudio.google.com/apikey") != NULL,
           "Got %s", jn_window_ai_line (win));

  /* Not a key: said in the menu, which stays open with what was typed. */
  gtk_menu_button_popup (GTK_MENU_BUTTON (gtk_widget_get_ancestor (menu, GTK_TYPE_MENU_BUTTON)));
  pump (50);
  fake->key_error = "That does not look like an API key.";
  gtk_editable_set_text (GTK_EDITABLE (entry), "hello");
  click (menu, "Save the key");
  jr_case (c, "refused: said here, still open", fake->key == NULL && gtk_widget_get_visible (menu) &&
           strstr (jn_window_ai_line (win), fake->key_error) != NULL &&
           g_strcmp0 (gtk_editable_get_text (GTK_EDITABLE (entry)), "hello") == 0, "Kept %s; says %s", fake->key,
           jn_window_ai_line (win));

  /* A key: kept, the menu closes, and nothing of it stays on screen. */
  fake->key_error = NULL;
  gtk_editable_set_text (GTK_EDITABLE (entry), KEY);
  click (menu, "Save the key");
  jr_case (c, "saved", g_strcmp0 (fake->key, KEY) == 0 && !gtk_widget_get_visible (menu) &&
           strstr (jn_window_status (win), "login keyring") != NULL, "Kept %s; status %s", fake->key, jn_window_status (win));
  jr_case (c, "the entry is empty again", *gtk_editable_get_text (GTK_EDITABLE (entry)) == '\0', "Got text");

  /* Agreeing to the sign-in's way was not agreeing to this one. */
  jn_db_set_setting (db, "ai_consent", "yes");
  started = jn_window_enhance (win);
  pump (200);
  GtkWidget *ask = question (win);
  jr_case (c, "a key asks again, with its own terms", !started && fake->calls == 0 && ask != NULL &&
           says (ask, "a stand-in AI") && says (ask, "free tier"), "started %d, asked %d", started, ask != NULL);
  if (ask != NULL)
    click (ask, "Send to the AI");
  g_autofree char *agreed = jn_db_get_setting (db, "ai_consent_key");
  jr_case (c, "agreed: sent, and remembered", fake->calls == 1 && g_strcmp0 (agreed, "yes") == 0, "calls %d, setting %s",
           fake->calls, agreed);
  pump (200);
  started = jn_window_enhance (win);
  jr_case (c, "not asked twice", started && fake->calls == 2, "started %d, calls %d", started, fake->calls);
  pump (200);

  /* Forgotten: back to nothing. */
  GtkWidget *button = gtk_widget_get_ancestor (menu, GTK_TYPE_MENU_BUTTON);
  gtk_menu_button_popup (GTK_MENU_BUTTON (button));
  pump (50);
  jr_case (c, "the menu says what is used", strstr (jn_window_ai_line (win), "Enhance uses a stand-in AI") != NULL &&
           gtk_widget_get_visible (forget), "Got %s", jn_window_ai_line (win));
  click (menu, "Forget the key");
  jr_case (c, "forgotten", fake->key == NULL && !gtk_widget_get_visible (menu) &&
           strstr (jn_window_status (win), "forgotten") != NULL, "Kept %s; status %s", fake->key, jn_window_status (win));

  /* A key typed but not saved does not wait in the menu. */
  gtk_menu_button_popup (GTK_MENU_BUTTON (button));
  pump (50);
  gtk_editable_set_text (GTK_EDITABLE (entry), KEY);
  gtk_menu_button_popdown (GTK_MENU_BUTTON (button));
  pump (100);
  jr_case (c, "closed: not left in the entry", *gtk_editable_get_text (GTK_EDITABLE (entry)) == '\0', "Got text");

  /* The other way round: a key's yes is not the sign-in's. */
  jn_db_set_setting (db, "ai_consent", "no");
  fake->access = JN_AI_SIGN_IN;
  started = jn_window_enhance (win);
  pump (200);
  ask = question (win);
  jr_case (c, "the sign-in asks for itself", !started && ask != NULL && !says (ask, "free tier"), "started %d, asked %d",
           started, ask != NULL);
  close_other_windows (GTK_WINDOW (win));
  pump (50);
}

static void
test_ai_key (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  JnDb *db = jn_db_open (path, NULL);
  JnWindow *win = jn_window_new (NULL, db, dir);
  Fake fake = FAKE_AI ("## Idea");
  fake.access = JN_AI_NONE;
  jn_window_set_enhancer (win, &fake.base);
  jn_window_set_opener (win, record_launch);
  gtk_window_present (GTK_WINDOW (win));
  jn_window_add_subject (win, "OS");
  jn_window_add_topic (win, "Paging");
  type (jn_window_editor (win), "- a page table maps pages to frames");
  pump (100);
  GtkWidget *menu = jn_window_ai_menu (win);
  GtkWidget *entry = find_type (menu, GTK_TYPE_PASSWORD_ENTRY);
  JrCases c = { "ai key", 0, 0 };
  jr_case (&c, "the key is typed hidden", entry != NULL, "Expected a password entry");
  if (entry != NULL)
    ai_key_cases (&c, win, &fake, entry);
  jr_cases_done (&c);
  g_clear_pointer (&opened_uri, g_free);
  gtk_window_destroy (GTK_WINDOW (win));
  pump (50);
  g_free (fake.note);
  g_free (fake.subject);
  g_free (fake.topic);
  g_free (fake.links);
  g_free (fake.style);
  g_free (fake.key);
  remove_tree (dir);
}

/* ---- the header --------------------------------------------------------------- */

/* The header with every button in it (as under the start screen) fits the
 * window Notes opens (1080 px), however long the topic's name: a header
 * that needs more makes the window wider than you left it. */
static void
header_fits (JnWindow *win)
{
  int least = 0;
  gtk_widget_measure (gtk_window_get_titlebar (GTK_WINDOW (win)), GTK_ORIENTATION_HORIZONTAL, -1, &least, NULL, NULL,
                      NULL);
  g_assert_cmpint (least, <=, 1080);
}

static void
test_header_fits (void)
{
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "notes.db", NULL);
  GtkCssProvider *css = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (css, "/io/github/biswas2200/Journal/Notes/notes.css");
  gtk_style_context_add_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  JnWindow *win = jn_window_new (NULL, jn_db_open (path, NULL), dir);
  Fake fake = FAKE_AI ("## Idea");
  jn_window_set_enhancer (win, &fake.base);
  jn_window_set_drive (win, &fake_drive_new ()->base);
  Left left = { 0, 0 };
  jn_window_set_navigation (win, on_left, &left);
  gtk_window_present (GTK_WINDOW (win));
  jn_window_add_subject (win, "Data structures and algorithms");
  jn_window_add_topic (win, "Prefix sums, difference arrays and the two-pointer method");
  pump (100);
  header_fits (win);
  gtk_window_destroy (GTK_WINDOW (win));
  pump (50);
  gtk_style_context_remove_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css));
  g_object_unref (css);
  remove_tree (dir);
}

/* ---- memory: nothing keeps growing ---------------------------------------- */

static gsize
heap_in_use (void)
{
  malloc_trim (0);
  struct mallinfo2 mi = mallinfo2 ();
  return mi.uordblks + mi.hblkhd;
}

typedef struct {
  char  *path, *exports, *backups;
  gint64 heaps, tries, first, second;
} Tour;

/* One visit to everything Notes does, from opening a window to closing
 * it: two topics, typing and saving, Markdown mode with its preview, an
 * enhanced copy and the topic reference, export, a new session left
 * empty (dropped), the study clock, a backup. It changes no counts, so
 * whatever it leaves behind is a leak, not more notes. */
static void
tour (Tour *t)
{
  JnDb *db = jn_db_open (t->path, NULL);
  JnWindow *win = jn_window_new (NULL, db, t->exports);
  jn_window_set_backup_dir (win, t->backups);
  gtk_window_present (GTK_WINDOW (win));
  pump (30);
  JnEditor *e = jn_window_editor (win);

  jn_window_open_session (win, t->first);
  jn_editor_focus (e);
  type (e, "x⌫");
  jn_window_save (win);
  jn_editor_set_markdown (e, TRUE);
  pump (300); /* the preview */
  jn_editor_set_markdown (e, FALSE);
  jn_window_open_session (win, t->second); /* has an enhanced copy */
  pump (30);
  jn_window_open_reference (win, t->tries);
  pump (30);
  g_autofree char *file = jn_window_export (win, NULL);
  jn_window_open_topic (win, t->heaps);
  type (e, "y⌫"); /* a new session, left empty: dropped on leaving */
  JnClockBar *clock = jn_window_clock_bar (win);
  jn_clock_bar_toggle (clock);
  jn_clock_bar_toggle (clock);
  jn_clock_bar_reset (clock);
  click_row (win, "Tries");
  click_row (win, "DSA");

  gtk_window_close (GTK_WINDOW (win));
  pump (30);
}

static void
test_no_growth (void)
{
  if (RUNNING_ON_SANITIZER && g_getenv ("JR_TOURS") == NULL)
    {
      g_test_skip ("heap numbers are not meaningful under a sanitizer");
      return;
    }
  if (g_str_equal (G_OBJECT_TYPE_NAME (gdk_display_get_default ()), "GdkBroadwayDisplay"))
    {
      g_test_skip ("Broadway keeps per-surface caches; heap numbers need a real compositor");
      return;
    }
  g_autofree char *dir = g_dir_make_tmp ("notes-ui-XXXXXX", NULL);
  Tour t = { g_build_filename (dir, "notes.db", NULL), g_build_filename (dir, "exports", NULL),
             g_build_filename (dir, "backups", NULL), 0, 0, 0, 0 };
  JnDb *db = jn_db_open (t.path, NULL);
  gint64 dsa = jn_db_add_subject (db, "DSA");
  t.heaps = jn_db_add_topic (db, dsa, "Heaps");
  t.tries = jn_db_add_topic (db, dsa, "Tries");
  t.first = jn_db_start_session (db, t.heaps, 100);
  jn_db_save_session (db, t.first, "# Heaps\n- sift down\n  - O(log n)\n\u2192 heapify", "https://a.example", 200);
  t.second = jn_db_start_session (db, t.tries, 300);
  jn_db_save_session (db, t.second, "# Tries\n- prefix tree", "", 400);
  jn_db_set_enhanced (db, t.second, "## Tries\n\n- a tree of prefixes [1]\n\n```c\nint x;\n```\n", "test", 500);
  jn_db_close (db);

  for (int i = 0; i < 5; i++) /* GTK's own caches settle */
    tour (&t);
  gsize before = heap_in_use ();
  int tours = g_getenv ("JR_TOURS") ? atoi (g_getenv ("JR_TOURS")) : 30;
  for (int i = 0; i < tours; i++)
    tour (&t);
  gsize after = heap_in_use ();
  g_test_message ("heap before %zu KiB, after %d tours %zu KiB", before / 1024, tours, after / 1024);
  /* 30 tours open and close 30 windows; allow only cache noise. */
  g_assert_cmpint ((gssize) after - (gssize) before, <, 256 * 1024);

  db = jn_db_open (t.path, NULL);
  g_assert_cmpint (sessions_of (db, t.heaps), ==, 1); /* nothing piled up either */
  jn_db_close (db);
  g_free (t.path);
  g_free (t.exports);
  g_free (t.backups);
  remove_tree (dir);
}

int
main (int argc, char **argv)
{
  g_setenv ("GSK_RENDERER", "cairo", FALSE);
  g_test_init (&argc, &argv, NULL);
  if (!gtk_init_check ())
    {
      g_test_skip ("no display");
      return 77;
    }
  /* Inside the same file lock as the real Notes. */
  JnJailPaths *paths = jn_jail_default_paths ();
  g_autoptr (GError) error = NULL;
  g_assert_true (jn_jail_enter (paths, &error));
  jn_jail_paths_free (paths);

  g_test_add_func ("/notes-ui/round-trip", test_round_trip);
  g_test_add_func ("/notes-ui/typing", test_typing);
  g_test_add_func ("/notes-ui/undo", test_undo);
  g_test_add_func ("/notes-ui/cursor-skips-prefix", test_cursor_skips_prefix);
  g_test_add_func ("/notes-ui/toolbar", test_toolbar);
  g_test_add_func ("/notes-ui/markdown-mode", test_markdown_mode);
  g_test_add_func ("/notes-ui/markdown-preview", test_markdown_preview);
  g_test_add_func ("/notes-ui/window-flow", test_window_flow);
  g_test_add_func ("/notes-ui/enhance", test_enhance);
  g_test_add_func ("/notes-ui/md-view", test_md_view);
  g_test_add_func ("/notes-ui/clock-bar", test_clock_bar);
  g_test_add_func ("/notes-ui/study-clock", test_study_clock);
  g_test_add_func ("/notes-ui/save-failure", test_save_failure);
  g_test_add_func ("/notes-ui/backups", test_backups);
  g_test_add_func ("/notes-ui/sidebar-highlight", test_sidebar_highlight);
  g_test_add_func ("/notes-ui/sidebar-folds", test_sidebar_folds);
  g_test_add_func ("/notes-ui/drive", test_drive);
  g_test_add_func ("/notes-ui/drive-sign-in", test_drive_sign_in);
  g_test_add_func ("/notes-ui/close-while-enhancing", test_close_while_enhancing);
  g_test_add_func ("/notes-ui/report", test_report);
  g_test_add_func ("/notes-ui/ai-key", test_ai_key);
  g_test_add_func ("/notes-ui/header-fits", test_header_fits);
  g_test_add_func ("/notes-ui/no-growth", test_no_growth);
  return g_test_run ();
}
