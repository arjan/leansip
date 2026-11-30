# Bridges

Some accounts cannot be reached by baresip directly: the provider wants its own tunnel, a
login that is not SIP digest, or an address that changes on every login. A **bridge** is a
helper program that handles that part and offers baresip a plain SIP endpoint on the local
machine. leansipd runs it for the profile, next to baresip:

```
baresip --SIP/RTP--> bridge (127.0.0.1:<port>) --whatever the provider needs--> provider
```

A profile gets a bridge with a `[profiles.<name>.bridge]` table:

```toml
[profiles.office]
aor = "sip:alice@pbx.local"           # what baresip registers as (the bridge maps it)
auth_user = "alice@example.com"       # handed to the bridge
password = "…"                        # or password_cmd; handed to the bridge
outbound = "sip:127.0.0.1:5070"       # the bridge's SIP port
account_params = { regint = 100 }

[profiles.office.bridge]
command = ["~/bin/pbx-bridge", "--ca", "/etc/pbx-bridge/ca.pem"]  # program + arguments, no shell
env = { BRIDGE_REALM = "pbx.example.net" }  # optional extra environment
ready_timeout = 60                    # seconds to wait for READY (default 30; 0 = don't wait)
```

| Key | Meaning |
|---|---|
| `command` | Program and arguments as a list. Run directly, not through a shell. A leading `~/` in the program is expanded. Arguments show in `ps`; put secrets in `env` or the profile's `password` instead. |
| `env` | Extra environment variables (`NAME = "value"`, strings or integers). Names starting with `LEANSIP_` are reserved. |
| `ready_timeout` | How long leansipd waits for the bridge's first `READY` line before it starts baresip anyway, 0..3600 s. |

## Bridge control protocol

The contract between leansipd and a bridge is small, so any program in any language can be one.

### Start

leansipd starts the bridge **before baresip**, when the daemon starts and on
`leansipd_restart` (`leansipctl raw leansipd_restart`). The bridge inherits the daemon's
environment plus these variables, and then the `env` table:

| Variable | Value |
|---|---|
| `LEANSIP_PROFILE` | profile name |
| `LEANSIP_AOR` | the profile's `aor` |
| `LEANSIP_AUTH_USER` | the profile's `auth_user` (may be empty) |
| `LEANSIP_PASSWORD` | the profile's `password`, or the output of `password_cmd` (may be empty) |
| `LEANSIP_OUTBOUND` | the profile's `outbound` (may be empty) |
| `LEANSIP_RUNTIME_DIR` | the profile's private runtime directory (`$XDG_RUNTIME_DIR/leansip-<name>`, mode 0700) for state such as sockets or caches |

The password travels only in the environment, never on the command line, and is not logged.
`auth_user` and the password also stay in baresip's account as usual, so baresip answers a
digest challenge with them if the bridge's side ever sends one.

### READY

When the bridge can take SIP traffic, it prints one line to **stdout** that starts with
`READY`, terminated by a newline, and flushes:

```
READY sip=127.0.0.1:5070 aor=sip:alice@pbx.local
```

- leansipd only looks at the word `READY` at the start of the line. The rest is informational
  (by convention `key=value` pairs, such as the SIP address the bridge listens on and the AOR
  it expects). It is logged and passed on in the `BRIDGE_READY` event.
- leansipd starts baresip at the first `READY`, when `ready_timeout` runs out, or when the
  bridge exits before printing it, whichever comes first.
- `leansipd_restart` waits the same way before it answers, and refuses a second restart
  while one is waiting.
- A bridge may print `READY` again, for example after it reconnected upstream. Each time
  leansipd emits a `BRIDGE_READY` event. It does not restart baresip; baresip's next
  REGISTER refresh goes through the new connection.
- Nothing is sent to the bridge's stdin.

### Output

Every other line on stdout and stderr goes into the daemon log (`leansipctl log`), prefixed
with `bridge:`. Do not print secrets.

### Exit and restart

If the bridge exits on its own, leansipd emits `BRIDGE_EXITED` (param: exit code) and starts
it again after 1, 2, 5, 10, 30 and then 60 s. The series starts over once a run lasted a minute.
baresip keeps running meanwhile; its registration simply fails until the bridge is back. A
bridge should therefore exit on problems it cannot recover from by itself, and retry
transient ones (network loss) internally.

If the program cannot be executed at all (not found, not executable), leansipd does not start.

### Stop

When the daemon stops (`leansipctl stop`, SIGTERM, or the dialer that owns it closes),
leansipd stops baresip, then sends the bridge **SIGTERM** and gives it 3 s to clean up (for
example to unregister) before SIGKILL. The same happens before a restart. A SIGTERM that arrives
while leansipd still waits for the first `READY` stops the bridge the same way.

### Events

`leansipctl wait BRIDGE_READY` and `leansipctl wait BRIDGE_EXITED` see these events:

```json
{"class":"leansipd","type":"BRIDGE_READY","param":"READY sip=127.0.0.1:5070 aor=sip:alice@pbx.local"}
{"class":"leansipd","type":"BRIDGE_EXITED","param":"1"}
```

## Writing a bridge

A minimal bridge in shell, which only shows the protocol:

```sh
#!/bin/sh
# forward 127.0.0.1:5070/udp to the provider (illustration only)
echo "connecting as $LEANSIP_AUTH_USER" >&2
socat -T 600 UDP-LISTEN:5070,fork,bind=127.0.0.1 UDP:sip.example.com:5060 &
echo "READY sip=127.0.0.1:5070"
trap 'kill $!; exit 0' TERM
wait
```

A typical bridge, for a PBX that is only reachable through its vendor's tunnel, takes its
login from `LEANSIP_AUTH_USER`/`LEANSIP_PASSWORD`, its SIP port from `LEANSIP_OUTBOUND` and
the stable AOR from `LEANSIP_AOR`. It maps that AOR to the address the PBX assigns per login
and prints `READY` once the tunnel is up.
