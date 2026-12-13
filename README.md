# XXX-TOOLS

Updates for **XXX-TOOLS**, a gaming PC optimizer for Windows.

XXX-TOOLS 2.5.0 and newer update themselves from this page: shortly after the app starts, and then every 3 hours, it
reads [`update/version.txt`](update/version.txt), and when that's newer it downloads the files in `update/<version>/`
and installs them the next time it starts (or while it's in the tray and you're not gaming). Settings > Updates in
the app shows what's happening and has a **Check now** button.

## Getting XXX-TOOLS

Open the newest folder in [`update`](update) and download `XXX-TOOLS.exe` (the download button is at the top right of
the file page). You only need to do this once: after that, it keeps itself up to date.

## Is it safe?

Every version here is signed. The app only installs a download if it's newer than the copy you have and its
signature (`XXX-TOOLS.exe.sig`) matches the XXX-TOOLS update key built into the app. A file that has been changed,
or one signed with any other key, is thrown away.

| File | What it is |
| --- | --- |
| `update/version.txt` | the newest version number |
| `update/<version>/XXX-TOOLS.exe` | the app |
| `update/<version>/XXX-TOOLS.exe.sig` | its signature |
| `update/<version>/notes.txt` | what's new, shown in Settings > Updates |
