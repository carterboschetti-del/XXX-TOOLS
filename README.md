# XXX-TOOLS

Updates for **XXX-TOOLS**, a gaming PC optimizer for Windows.

XXX-TOOLS 2.5.0 and newer update themselves from this page: shortly after the app starts, and then every 3 hours, it
checks the newest release here, downloads it, and installs it the next time it starts (or while it's in the tray
and you're not gaming). Settings > Updates in the app shows what's happening and has a **Check now** button.

## Getting XXX-TOOLS

Download `XXX-TOOLS.exe` from the newest release on the [Releases](../../releases/latest) page. You only need to do
this once: after that, it keeps itself up to date.

## Is it safe?

Every release here is signed. The app only installs a download if it's newer than the copy you have and its
signature (`XXX-TOOLS.exe.sig`) matches the XXX-TOOLS update key built into the app. A file that has been changed,
or one signed with any other key, is thrown away.

Each release has four files:

| File | What it is |
| --- | --- |
| `XXX-TOOLS.exe` | the app |
| `XXX-TOOLS.exe.sig` | its signature |
| `version.txt` | the version number the app checks |
| `notes.txt` | what's new, shown in Settings > Updates |
