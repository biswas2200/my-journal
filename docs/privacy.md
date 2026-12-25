# Privacy policy: Journal Notes

Last changed: 25 December 2026

Journal Notes ("Journal & Notes") is a desktop app for Linux: a private
journal and a separate Notes app for study notes. It runs on your own
computer. There is no server of ours, no account with us, and nothing
you write is ever sent to the developer.

## What stays on your computer

- **The Journal** is offline. It has no network access at all: the
  program blocks itself from the network, and the system's AppArmor
  profile (installed with it) blocks it again from outside. Its entries
  are encrypted on your disk.
- **Notes** keeps your subjects, topics, notes and study time in
  `~/.local/share/journal-notes/` on your computer, with daily backup
  copies in the same folder. Notes cannot open the Journal's files.

Nothing below happens unless you turn it on yourself.

## Google Drive backup (optional)

If you choose **☁ Drive → Sign in with Google** in Notes, Google asks you
to allow Journal Notes to "see, edit, create and delete only the
specific Google Drive files you use with this app". This is Google's
`drive.file` permission. With it, Journal Notes:

- creates a folder named "Notes" in your My Drive, a folder per subject
  in it, and one Google Doc per topic, holding that topic's notes;
- replaces the text of those Docs when you back up again (Google keeps
  the earlier versions in each Doc's version history);
- reads those Docs back, to check they hold the same text as your notes;
- reads who can open those Docs, only to warn you if anyone besides you
  can;
- looks among the files it made itself, so it never makes one twice.

It **cannot see, open or change any other file** in your Google Drive:
Google does not allow it with this permission.

Your notes travel directly from your computer to Google over an
encrypted connection. The lasting part of your Google sign-in is kept
in your computer's login keyring; the short-lived (one hour) part only
in memory. **Sign out** in Notes asks Google to cancel the sign-in and
forgets it on your computer.

### Use of Google user data

Journal Notes uses Google user data only to back up your own notes to
your own Google Drive and to check those backups, as described above.
It does not use it for anything else, does not show advertising, does
not sell or give it to anyone, and does not use it to train AI models.
No person reads it. Journal Notes' use and transfer of information
received from Google APIs adheres to the
[Google API Services User Data Policy](https://developers.google.com/terms/api-services-user-data-policy),
including the Limited Use requirements.

## AI enhanced copy (optional)

If you choose **✦ Enhance** on a study session, Notes sends to Google's
Gemini model, with your own access to it (a Gemini API key of yours, or
your own Google Cloud sign-in; Notes comes with neither):

- that session's note and the names of its subject and topic;
- the text of the web pages you listed as its sources (Notes fetches
  them from those websites, so they see a request from your computer);
- a few short samples of your other notes, so the copy reads like you.

Notes asks you before the first time, once for each kind of access,
because Google's terms for them differ:

- **With an API key**, the
  [Gemini API terms](https://ai.google.dev/gemini-api/terms) apply. On
  its free tier, Google may use what is sent and the answers to improve
  its products, and people there may read them. With billing turned on
  for the key's project, they are not used that way.
- **With a Google Cloud sign-in**, Google Cloud's terms for your project
  apply.

An API key you save in Notes is kept in your computer's login keyring
and is sent only to Google, with your request.

The developer of Journal Notes receives none of this. Your note itself
is never changed: the enhanced copy is saved beside it, on your computer.

## Reporting a problem (optional)

**⚑ Report** opens a form on the project's GitHub page in your browser.
The form's address carries the app's version and your system
(distribution, kernel and GTK versions), so GitHub receives them when
the page opens. Nothing is posted until you fill in the form and submit
it on GitHub yourself, under your GitHub account; GitHub's privacy
statement applies there. No note or journal text is ever included.

## What Journal Notes never does

- No analytics, tracking, advertising or crash reports sent anywhere.
- No account with the developer, no server of the developer's.
- No sale or sharing of your data with anyone.

## Removing your data

- **From Google:** in Notes, **☁ Drive → Sign out**, or remove "Journal
  Notes" at
  [myaccount.google.com/permissions](https://myaccount.google.com/permissions).
  Your backups stay in your Drive until you delete the "Notes" folder
  there.
- **From your computer:** delete `~/.local/share/journal-notes/` (Notes
  and its backups), `~/Documents/Notes/` (exports and rescue copies),
  `~/.local/share/journal/` (the Journal) and `~/.config/journal-notes/`,
  and remove "Journal Notes: Google Drive", "Journal Notes: Gemini API
  key" (and the Journal's own item, if you set a PIN) from your login
  keyring, in the Passwords and Keys app. **▾ → Forget the key** beside
  Enhance removes the API key too; delete it in Google AI Studio to stop
  it everywhere.

## Changes and questions

Changes to this policy are made in the open, in this file's history:
[docs/privacy.md](https://github.com/biswas2200/my-journal/commits/main/docs/privacy.md).
Questions: open an issue at
[github.com/biswas2200/my-journal/issues](https://github.com/biswas2200/my-journal/issues).
