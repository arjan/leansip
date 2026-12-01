# Configuration

All profiles live in `~/.config/leansip/leansip.toml`; `$LEANSIP_CONFIG` or `--config` points at
another file. A profile is one SIP account and runs its own leansipd and baresip.

The file can hold passwords, so leansip refuses to read it unless it belongs to you and is not
readable by anyone else (`chmod 600`). Unknown keys are errors, so a typo never silently drops a
setting.

## Coming from baresip

When the dialer starts and the config file does not exist yet, it looks for baresip setups in
your home directory (`~/.baresip`, `~/.baresip2`, `~/.baresip-work`, ...). Each account line in
their `accounts` files becomes a profile named after its directory (`baresip`, `baresip2`,
`baresip-work`; a second account in one directory gets `-2`). It shows what it found and writes
the file only after you choose Import.

Only your own choices are carried over. A `config` setting is left out when it matches what
baresip writes into a new config (leansip runs `baresip -f <temp dir> -t 1` once to find out) or
leansip's built-in setting, and so are settings leansipd manages, video settings, the user
interface modules, and account parameters at baresip's default (`answermode=manual`,
`regint=3600`, `pubint=0`, `ptime=20`). baresip's `uuid` file is not used: leansip derives an
instance id per profile. Passwords are copied into the file as `password`; switch to
`password_cmd` afterwards if you keep them in a password manager. An account leansip cannot
express (an outbound proxy with `;` parameters, for example) is listed with the reason and left
out.

## Which profile

`--profile`/`-p` if given, else `$LEANSIP_PROFILE`, else `default_profile`, else the only profile
in the file.

## A minimal profile

Most profiles need only the address, the password and, behind a proxy, the outbound proxy:

```toml
[profiles.desk]
aor = "sip:phone1@pbx.example.com"
password_cmd = "rbw get sip-desk"
outbound = "sip:127.0.0.1:5060"    # only when the provider needs one
```

Everything else has a default: UDP for `sip:` addresses, the user part of `aor` as `auth_user`,
an instance id derived per machine (see "Instance id"), and the built-in baresip settings (see
"baresip settings"). Add a `[profiles.<name>.baresip]` table only for what should differ.

## Example with every option

```toml
default_profile = "desk"

[baresip]                          # baresip settings for every profile
audio_player = "pulse,"
audio_source = "pulse,"

[phonebook]                        # Alt+<digit> in the dialer; for every profile
1 = "0612345678"
2 = "sip:helpdesk@pbx.example.com"

[profiles.desk]
display_name = "Desk"              # optional; the SIP display name the far end sees
label = "Desk phone"               # optional; the dialer's name for it (default: display_name,
                                   #   else the address, which stays in the label's tooltip)
shortcut = 1                       # optional; Ctrl+1 switches the dialer to this profile
aor = "sip:phone1@pbx.example.com" # sip:user@domain[:port], or sips:
transport = "udp"                  # optional: udp, tcp or tls
auth_user = "phone1"               # optional; defaults to the user part
password_cmd = "rbw get sip-desk"  # or: password = "..."
outbound = "sip:127.0.0.1:5060"    # optional outbound proxy
account_params = { audio_codecs = "opus/48000/2,PCMA/8000/1", regint = 600 }
uuid = "..."                       # optional; see "Instance id"
record = false                     # record every call (like --record)
record_dir = "~/leansip-calls"     # optional; default <runtime dir>/recordings
confirm_dial = false               # true: `leansipctl dial` needs --yes (for real trunks)

[profiles.desk.baresip]            # this profile only; wins over [baresip]
jitter_buffer_delay = "5-10"
module_app = ["account.so", "contact.so", "debug_cmd.so", "menu.so"]

[profiles.desk.phonebook]          # this profile only; wins over [phonebook] per digit
2 = "940"
0 = "+31201234567"
```

## Switching profiles in the dialer

Ctrl+<digit> in the dialer switches its window to the profile with that `shortcut` (each digit at
most once in the file). The file is read again at that moment, so a new shortcut works without
restarting. The old profile's leansipd stops, and unregisters, if the dialer started it; one that
`leansipctl start` started keeps running. Switching waits until there is no call, and when another
dialer window already serves the profile, that window comes to the front instead.

## Phonebook

Alt+<digit> in the dialer puts that digit's phonebook number in the number field; Enter then
dials it, so a wrong key never places a call. The keys are the digits `0` to `9`, and a value
is a number (`0612345678`, `+31201234567`) or a `sip:` address, without spaces, quotes,
backslashes or `; < >`.

`[phonebook]` applies to every profile. `[profiles.<name>.phonebook]` adds entries for one
profile and replaces shared entries with the same digit; the example above gives `desk` the
numbers 0612345678 (Alt+1), 940 (Alt+2) and +31201234567 (Alt+0). The file is read again at
each key press, so edits work without restarting. Alt+<digit> does nothing during a call.

### Saving from the dialer

Type a number, press Alt+<digit>, and the dialer asks whether to save it as that entry. Enter
saves it in `[phonebook]` for every profile, Alt+Enter in this profile's own phonebook, and Esc
or any other key cancels. A number that Alt+<digit> just filled in is not offered again: the
next Alt+<digit> fills in that entry instead, until you change the number.

Saving edits `leansip.toml` in place. Only the entry's line changes, or one line is added under
the table's header (a missing table goes at the end of the file); comments, order and everything
else stay as they were. Before writing, leansip parses the edited text and checks that the only
difference is that one entry; otherwise nothing is written. The file is replaced in one step
and stays mode 600, and when `leansip.toml` is a link, the file it points to is changed. A
phonebook written as an inline table (`phonebook = { … }`) or with dotted keys has to be edited
by hand; the dialer says so.

When you save for all profiles but the current profile has its own entry for that digit, the
profile's entry still wins, and the dialer tells you.

## Passwords

`password` holds the password itself. `password_cmd` runs with `/bin/sh -c` each time leansipd
starts baresip; the first line it prints is the password, and a failing command stops the start.
It may take up to a minute, for instance while a password manager asks to be unlocked; after
that it is killed together with anything it started. A password must not contain spaces, quotes
or `; < >`.

## Instance id

baresip sends an instance id (`+sip.instance`) with each registration, so the registrar can tell
a restarted phone from a second one. Without `uuid`, leansip derives it from `/etc/machine-id`,
the profile name and `aor`: it stays the same across restarts and reboots and differs on another
machine that uses the same file. Renaming the profile or changing `aor` gives a new one; the
registrar then keeps the old binding until it expires. Only a hash of the machine id is sent.
Set `uuid` to pin a specific id, for instance one an older baresip setup used.

## Account parameters

`account_params` adds parameters to baresip's account line: codecs (`audio_codecs`), the
registration interval (`regint`, 0 = never register), `medianat`, `answermode` and so on.
`auth_user`, `auth_pass`, `outbound` and `transport` are set on the profile itself.

## baresip settings

leansip starts from a built-in baresip configuration: audio over ALSA at 48 kHz, opus, G.722 and
G.711, STUN/TURN/ICE. `[baresip]` and `[profiles.<name>.baresip]` change it:

- A key replaces every line with that name; a profile's key wins over the shared one.
- A list gives one line per element: `module = ["g711.so", "aufile.so"]` replaces the whole
  module list, while `module_app = [...]` leaves `module` alone.
- An empty list removes the setting: `opus_bitrate = []`.
- `true`/`false` become `yes`/`no`; numbers are written as they are.

leansip always adds what it needs itself (its control connection, call and account modules,
`aufile` for playing audio into calls, `sndfile` when recording) and removes console UI modules.
A `sip_cafile` that does not exist is left out, since baresip would not start with it. Without
CA certificates baresip accepts any TLS server certificate, so a profile that uses TLS (`sips:`,
`transport = "tls"` or a `sips:` outbound proxy) refuses to start unless `sip_cafile` names an
existing file or `sip_capath` an existing directory. The default is
`/etc/ssl/certs/ca-certificates.crt`, from the `ca-certificates` package.

The settings themselves are baresip's: see the comments in the `config` file baresip writes on
its first run, or [baresip's documentation](https://github.com/baresip/baresip/wiki).

## Bridges

A profile can run a helper program next to its baresip, for providers that need a tunnel or
their own login (a `[profiles.<name>.bridge]` table with `command`, `env` and `ready_timeout`).
leansipd starts it before baresip, hands it the profile (address, `auth_user`, password) in its
environment, waits for its `READY` line and stops it with the daemon. See [bridge.md](bridge.md)
for the keys and the bridge control protocol.

## Applying changes

Edits apply the next time leansipd starts baresip (and the profile's bridge): close the dialer (or `leansipctl stop`), or
run `leansipctl raw leansipd_restart`, which reloads the profile and keeps the running baresip if
the file has an error. `--record` and `record_dir` only change with a new daemon.

## Test profiles without a SIP server

Two profiles can call each other on the loopback interface without registering and without a
sound card; see "Local test calls without a SIP server" in [leansipctl.md](leansipctl.md).
