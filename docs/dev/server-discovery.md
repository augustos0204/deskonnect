# Server discovery contract

`deskflow-core discover --json` returns one UTF-8 JSON document on stdout. Diagnostics go to stderr. Each invocation produces a fresh snapshot. Consumers should replace the previous snapshot after a successful refresh, handle an empty list, and reject unknown schema versions. The optional boolean `multicastUnavailable` signals that no eligible interface could receive announcements. Saved-server lookup can still return results. New optional fields may be added to version 1. [JSON Schema](discovery-v1.schema.json)

```json
{
  "schemaVersion": 1,
  "servers": [
    {"name":"Studio","host":"192.0.2.20","port":24800,"protocol":"barrier","os":"macos","tls":true}
  ]
}
```

The endpoint key is the pair `(host, port)`. The port is the **server TCP port**. IPv6 hosts are unbracketed in JSON and retain the interface scope where required, for example `fe80::42%en0`. Use brackets when combining an IPv6 host and a port in a single address string. Different interfaces may expose multiple usable endpoints for the same machine. The display name can be shared by multiple machines.

## Local announcements

A running server publishes a small JSON datagram on the interfaces on which it can accept connections. Clients listen on UDP port 24801, groups `239.255.24.80` and `ff12::60e0`. This is a Deskflow-specific multicast protocol. Announcements have a hop limit of one, a period of 750 ms and a maximum payload of 1200 bytes. A refresh listens for 2200 ms. The datagram includes `service: "deskflow"`, `schemaVersion: 1`, `name`, `port`, `protocol`, `os` and `tls`. The receiver takes the host from the UDP source address. The name, OS, protocol family and TLS flag are advertised metadata. Connecting requires an explicit selection and the normal client trust policy.

## Finding legacy servers on the LAN

The desktop **Buscar servidores** button passes `--lan` on every search. The core checks TCP port 24800 on active, directly connected IPv4 broadcast networks. On prefixes larger than a /24 it checks the 256-address block containing the local interface address. It skips this computer, duplicate endpoints and subnet broadcast/network addresses (both hosts on /31 links are usable). It probes up to 48 destinations concurrently with an 1800 ms deadline per batch.

A row requires a compatible framed Barrier or Synergy greeting using the TLS mode selected in the client profile. For TLS, the initial lookup uses no client identity and does not change the trust store. Servers requiring client authentication can be retried with the profile certificate when their server fingerprint is already trusted. Connecting remains a separate action with normal fingerprint validation. Legacy greetings contain no OS or computer name, so the UI shows the address and an unknown OS. The optional saved-host lookup also supports custom ports.

## Saved legacy servers

Add `--known` to include previously configured destinations. Add `--settings <path>` to select a Deskflow INI for this lookup. The client consults up to 32 distinct addresses from the current server setting and recent hosts. It opens a bounded connection under the profile's TLS policy and reads the server's framed Hello. It sends no HelloBack or input events. A compatible response is listed with the observed peer address, configured host as display name and `os: "unknown"`, since the legacy greeting contains no OS. Unreachable, untrusted or incompatible peers are omitted. Unknown TLS peers can still go through the normal manual connection and fingerprint confirmation. A legacy endpoint on a custom port must be saved with that port or use the configured default.

## Verification

With tests enabled, build the project and run `ctest --test-dir build/src/unittests -R Discovery --output-on-failure`. The parser tests validate the announcement boundary. The CLI integration tests use temporary profiles and local TCP fixtures, including fragmented greetings and TLS trust decisions. The UI and its native session library consume the same discovery contract.

The optional `product` field identifies the advertised application (`deskonnect` or `deskflow`). Deskonnect includes it in multicast announcements. Readers ignore other product values. Legacy greetings identify only the protocol family. Product metadata carries no TLS trust.
