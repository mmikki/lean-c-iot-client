# The relay in a tunnel: an integrator's guide

A site with one Linux device that has the modem, and FreeRTOS devices that reach the cloud through it. The Linux device passes on their encrypted
connections, inside a WireGuard tunnel of its own. The devices' firmware needs no change.

**For** the integrator who sets up such a site and the cloud's end of it. Every file here is in [`app/site/`](../app/site/), and
[`test_relay.py`](../tests/system/test_relay.py) runs these same files with real network namespaces, so what this guide shows has been tried. Section 9 says what hasn't.

[site-connectivity.md](site-connectivity.md) compares this with a gateway that ends the devices' connections itself, and says when that is worth its cost.

## 1. What you get, and what you don't

| You get | You don't get |
|---|---|
| One modem, one SIM card and one antenna for the site | Storage: in an outage each device keeps a few messages and refuses the rest (section 6) |
| Each device proven to the cloud by its own IDevID, from end to end | Any view of the content at the site |
| A Linux device that can stop the devices, but not read, change or imitate them | A site that works on without the cloud |
| A port for the devices that isn't on the internet | Fewer connections: the cloud still has one for each device |

```mermaid
flowchart LR
    D[FreeRTOS devices] -->|"mutual TLS, from end to end"| R
    subgraph Linux device
        N[Names, time] -.- D
        R[Relay] --> W1[WireGuard]
    end
    W1 ==>|"modem: only WireGuard's packets"| W2
    subgraph Cloud
        W2[WireGuard] --> H[Tunnel's end] --> B[(Broker)]
    end
```

## 2. The addresses in the examples

| Where | Address | Change it |
|---|---|---|
| The devices' network at the site, interface `lan` | `10.7.0.0/24`. The Linux device is `10.7.0.1` | To what fits the site. It may be the same at each site |
| The tunnel | The cloud's end is `10.9.0.1`. This site is `10.9.0.2` | **One for each site** |
| The cloud's public address | `192.0.2.1`, UDP port 51820 | Always |
| The broker's name | `broker.example.com` | Always: the name in the broker's certificate |

The interfaces are called `lan` and `wan` here. Put your own names in the firewall and the name server.

## 3. The site's Linux device

You need `haproxy`, `wireguard-tools`, `nftables` and `dnsmasq`, as Debian and others have them. Do it in this order, the firewall first.

1. **The firewall:** [`nftables-site.conf`](../app/site/nftables-site.conf). The devices reach the relay, names and time, and nothing else: no login to the Linux device either. From the modem and
   from the tunnel nothing can begin. If you need a login for maintenance, open it on purpose, and not on `lan`. **The file replaces all the rules there are:** put your own into it.
2. **No routing.** Leave `net.ipv4.ip_forward` at 0. Software for containers turns it on, and then only the firewall's rule stands between the devices and the internet.
3. **The tunnel:** [`wg-site.conf`](../app/site/wg-site.conf). Make the key on the device with `wg genkey`, and give only the public key (`wg pubkey`) to the cloud. Start it with the system: `systemctl enable --now wg-quick@wg-site`.
4. **The relay:** [`haproxy-site.cfg`](../app/site/haproxy-site.cfg). It has one destination, by address. **Never let it look the broker's name up:** the site's name server answers with the relay itself.
5. **Names:** [`dnsmasq-site.conf`](../app/site/dnsmasq-site.conf). It answers the broker's name with the relay's address, so each device connects to the relay and still checks the broker's real name.
6. **Time:** a time server for `lan`, such as chrony with `allow 10.7.0.0/24`. A device without a clock takes its firmware's build date, and accepts a server's certificate that has expired since (TLS-8).

**Three settings that matter:**

- **The idle time, 40 minutes.** A device may send nothing for a whole keep-alive, 300 s by default and 1,200 s at most, and a server waits 1.5 times that. A relay with less patience closes good connections again and again.
- **At most 4 connections from one address.** A faulty device can't use up the others' places.
- **`PersistentKeepalive = 25`.** A mobile network forgets the way back to the site when nothing passes. Without it, a command from the cloud waits until the site sends something. It costs about 6 MB a month (calculated).

## 4. The cloud

1. **The tunnel's end:** [`wg-cloud.conf`](../app/site/wg-cloud.conf), with one `[Peer]` and one address for each site. Open UDP port 51820, and nothing else, to the internet.
2. **To the broker:** [`haproxy-cloud.cfg`](../app/site/haproxy-cloud.cfg) takes connections on the tunnel's address and passes them to the broker unread. A broker that can listen on `10.9.0.1` itself needs no HAProxy.
3. **The broker stays as it is:** mutual TLS, and the rules of the [cloud guide](cloud-guide.md). A device is known by its certificate. The tunnel is one more wall, and never a reason to trust what comes through it.

**Limits by address no longer work as you expect.** The broker sees every site's devices come from the tunnel's end. If it limits connections or handshakes for each address, all sites share one limit. Raise it, or pass the sites' addresses on with HAProxy's
`send-proxy-v2` if your broker understands it.

**Two ends, if one mustn't fail.** The tunnel's end is a single point for all sites.

**To shut a site out,** remove its `[Peer]`, and load the file without stopping the others: `wg-quick strip wg-cloud | wg syncconf wg-cloud /dev/stdin`. To shut out one device, use the broker, as always.

## 5. The devices

| Setting | Value |
|---|---|
| Host | The broker's name, `broker.example.com`, as without a relay |
| Port | 8883, the relay's |
| Trust anchor | The CA of the **cloud's** broker, as without a relay |
| Name server | `10.7.0.1` |
| Time server | `10.7.0.1` |

So a device can be prepared without knowing whether its site has a relay. Only the network's own settings differ, and DHCP can give those.

**The Linux device's own client: outside the tunnel, if you can.** If the tunnel's settings are wrong, every device at the site is silent. A client that connects to the cloud directly is then the way to see it and repair it. If the cloud has no
public port at all, the repair is a visit.

## 6. In an outage

| What fails | What happens |
|---|---|
| **The link, for a short time** | The connections survive. Each device keeps as many QoS 1 messages as it has places (`IOTC_QOS1_SLOTS`), and `iotc_publish()` refuses the rest with `IOTC_E_FULL`. In the test, those that were kept arrived, and those that were refused were lost |
| **The link, for long** | The devices lose their connections and try again, more and more slowly. They register again by themselves |
| **The relay, or the Linux device** | The same. In the test, four devices were back as soon as the relay was |

**If readings must survive an outage,** the application stores them in each device, or the site needs a [gateway that stores](site-gateway.md).

## 7. What to watch

"The site is down" looks like 30 broken devices, if nobody looks at the Linux device. Let its own health report say:

- **How old the tunnel's last handshake is:** `wg show wg-site latest-handshakes`. While something passes, it is made again every two minutes or so. Older than five minutes means that the tunnel is down.
- **Whether the relay runs, and how many connections it has.**
- **Whether the clock is right.** See below.
- **Connections that the relay refused:** a device with a fault.

In the cloud, know which devices share a site, so that one alarm says "the site" and not each device.

## 8. Three traps

- **The clock.** WireGuard uses the system's time as a counter that must only go up, and [a clock that jumps back stops it](https://www.wireguard.com/known-limitations/). A Linux device without a battery for its clock may start in the past after a power cut. **So it must
  get the time outside the tunnel,** from the modem or a time server, before the tunnel can work.
- **The key is a file.** WireGuard has no certificates and doesn't use a TPM. Whoever copies `/etc/wireguard` can open the tunnel, and then stands before the broker, which still asks for a certificate. Encrypt the disk, and replace the key if a device is lost.
- **A network that lets no UDP through.** WireGuard uses nothing else. Mutual TLS between two relays, on TCP port 443, is the alternative. We haven't tried it.

**What it costs in bytes,** measured with ten devices: about 495 bytes for a small QoS 1 message instead of 294, and 30% more for connecting ([site-connectivity.md](site-connectivity.md), section 6.3).

## 9. What was tested, and what wasn't

[`test_relay.py`](../tests/system/test_relay.py) runs on each change to this repository:

- a device connects by name, publishes and answers a command, and no TCP packet passes outside the tunnel;
- the broker can't be reached from outside the tunnel, a device reaches only the relay and the name server, and nothing on the Linux device is open to the tunnel;
- several devices connect again after the relay restarts;
- a short cut keeps the connection;
- one device can't open more than 4 connections;
- the relay's idle time fits the longest keep-alive.

**Not tested:** a real modem and a mobile network, the time server, a clock that jumps, a second Linux device, many sites at one end, and AWS IoT Core. The firmware for FreeRTOS was tried through this tunnel by hand, on 2026-12-29 and with other files; the test in the repository uses the Linux client.
