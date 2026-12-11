# Security policy

## Public security improvements

Security enhancements and defense-in-depth improvements are welcome as public
pull requests when they do not disclose an exploitable vulnerability. Examples
include clearer documentation, safer defaults, and additional validation around
an already enforced security boundary.

## Private vulnerability reports

If you discover a way to escalate privileges, bypass authentication or
authorization, or otherwise gain unauthorized access, submit a
[private security report](https://github.com/Dey410/SunshineEnhancedforMac/security/advisories/new).
Do not disclose the exploit in a public issue or pull request before it has been
reviewed and coordinated with the maintainers. If you are unsure whether a
finding is a hardening suggestion or an exploitable vulnerability, report it
privately first.

Include the affected version, operating system, installation mode, required
access, reproduction steps, and the privileges obtained. For privilege
escalation reports, identify the starting account's permissions and the security
boundary crossed.

## Command execution

Sunshine Enhanced intentionally allows an authenticated operator to configure
applications and preparation commands. The presence of command execution alone
does not establish a vulnerability.

On macOS these commands run as the user who runs Sunshine Enhanced, with that
user's existing privileges. The `elevated` application option has no effect on
macOS: Sunshine Enhanced never requests administrator rights for a command.

Automated and AI-assisted scanners can overlook this distinction and assume that
a privileged service necessarily runs every configured command with its own
privileges. A report based only on that assumption, or on an administrator using
an intended configuration feature, does not demonstrate privilege escalation.
Validate the actual launch path and resulting process token before making that
claim.

Reports showing that an unauthorized caller can reach command execution, that a
standard user can obtain administrator or root privileges, or that another
security boundary can be bypassed are welcome and should be submitted privately.
