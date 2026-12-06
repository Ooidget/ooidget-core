# Security policy

## Reporting a vulnerability

Please report a vulnerability privately through GitHub's security advisories:
[Report a vulnerability](https://github.com/Ooidget/ooidget-core/security/advisories/new) (the repository's Security tab,
"Report a vulnerability"). Do not open a public issue or pull request for it.

Include what you found, a component or input that reproduces it and the commit or version. We will acknowledge a report
and keep you informed of the fix; there is no fixed response time promised for this early-stage project.

## What is in scope

ooidget-core reads untrusted documents (JSON) and runs their expressions and behaviours in a sandboxed QuickJS. In scope:
memory-safety errors in the core or the C API (`include/ooidget.h`), a document or script escaping its sandbox (reading
the file system, the network or the host's globals), and denial of service by input that should be refused (for example
deeply nested JSON, which the C API limits to 256 levels, or a script that ignores the engine's time and recursion
limits). Plugins (`plugin/ooidget_plugin.h`) run native code with the rights of the host process by design: a malicious
plugin is out of scope.

## Supported versions

Only the latest commit on `main` is supported (version 0.1.0 and earlier have no separate support).
