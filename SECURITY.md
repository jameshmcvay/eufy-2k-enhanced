# Security and sensitive data

Use the toolkit only on cameras and accounts you control. Keep SSH and the
camera's RTSP/ONVIF services on trusted networks; do not expose them directly to
the internet. RTSP and this ONVIF HTTP service do not provide transport encryption.

Do not post credentials, private installation directories, cloud tokens, SSH
keys, raw diagnostics, firmware backups or camera footage in public issues.
The toolkit's normal status output hides RTSP credentials. `--reveal` deliberately
displays them; review terminal output before sharing it.

## Reporting a vulnerability

Report security problems privately with GitHub's **Report a vulnerability**
button on this repository's Security tab, not in a public issue. Use it for
credential exposure, authentication bypasses or unsafe update/recovery behavior.
Do not disclose working exploit details in a public issue while arranging a
private report. Include the affected model/base version and minimal sanitized
reproduction steps.

Only the explicitly documented model/version combinations are reviewed. There
is no stable security-support window or automatic security-update guarantee yet.
