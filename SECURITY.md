# 🔒 Security policy

## Supported versions

Only the latest official release gets security fixes: update first, then check whether the problem is still there.
There are no separate fix branches for older versions. Unofficial test builds (the LAUNCHER page says so; they don't
update themselves) are not supported. This policy is not a promise that the project has been audited or is free of
vulnerabilities.

## Report a vulnerability privately

Use [Report a vulnerability](https://github.com/UC-Resurrected/UCMR/security/advisories/new) in this repository's
Security tab. Don't put exploit details in public issues, pull requests or Discord messages.

Include the launcher version, your operating system, the game (Uncharted 1, 2 or 3), the steps that show the
problem, what it lets an attacker do and, where it helps, a small proof of concept. Only test on your own computers
and accounts, or ones you have permission to test. In scope, for example:

- the launcher's self-update and the files it downloads;
- how the launcher keeps the online sign-in (the token file, the account settings);
- the multiplayer code: data another player sends during a match or in a lobby;
- the game starter and runtime reading files, settings and saves;
- the PS3 and PS4 package makers, the build and release workflows.

The community account server is run by a third party: report problems in the server itself to its operators. For a
problem in a third-party library (Qt, SDL, FFmpeg, BearSSL and others), say which one, so we can tell its
maintainers before anything goes public.

Never upload passwords, online account tokens, the launcher's settings or token files, game files, keys or unrelated
personal files. Logs and screenshots can contain account names, IP addresses and folder paths: check them before you
share them. Crashes, setup problems and feature ideas without a security impact belong in the public issue forms.

## Response and disclosure

We try to answer private reports within seven days. This is a volunteer project, so that is a goal, not a promise or
a fix deadline. We will check the report, keep you updated when we can, and agree with you on when the problem can
be made public once a fix is out. There is no bug bounty.
