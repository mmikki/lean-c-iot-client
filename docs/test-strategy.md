# Test strategy

How lean-c-iot-client is tested, from a change's first build to the
hardware reference devices, and how a product built on it can be tested
the same way. Decided by the owner on 2026-12-22.

**The rule:** each test level is defined by what it proves, not by the
tool that runs it, and every check runs at the lowest level that can
prove it. Every level up to the device's own software runs without
hardware, on every change. Hardware is scarce, so it is kept for what only
hardware can show.

This has three consequences:
- **Most problems are found early:** in a build or a unit test, in
  seconds, on any machine, rather than on a bench, in hours, on a board
  that someone has to free up.
- **The whole application can be tested without the hardware.** Work
  doesn't wait for boards, and a board that breaks or is shared doesn't
  stop anyone.
- **Hardware time goes where its value is highest:** the board port,
  real timings, the real key store, and physical inputs and outputs.
- **Security is shown, not assumed.** The client puts security first, so
  what it promises under attack is tested at the same levels as the rest:
  a hostile server, a forged peer, malformed data, and long runs that
  would expose a leak (section 6).

## 1. The levels

| Level | What it proves | Linux | FreeRTOS | Runs |
|---|---|---|---|---|
| **1. Static and build** | The code builds with both compilers, without warnings, in every configuration and at every log level. Its size is within MEM-2, its layout holds on the device's ABI, and static analysis finds nothing. | x86-64 container | Cortex-M4 cross-build | Every change |
| **2. Unit** | Each module's logic, on a fake platform layer: the edge cases, each file's lines and branches to its coverage floor, every parser of data from outside fuzzed, and every unit test again under the sanitizers | x86-64 | (shared) | Every change |
| **3. System, on the build host** | The client's behaviour as a whole: real TCP, TLS and MQTT, against Mosquitto and EMQX, with faults injected by tiny-test-harness's proxies. Also the Linux platform layer, and the key in a PKCS#11 token: SoftHSM2, or tpm2-pkcs11 on a software TPM | x86-64 and arm64, done | (none) | Every change |
| **4. The device, emulated** | The device's own software: its platform layer, network stack, token and storage, its memory figures, and the tests that need the firmware's exit code | QEMU x86-64 virtual machine, with systemd, the shipped unit and a TPM, done | QEMU `mps2-an386`, done | Every change |
| **5. The device itself** | The board port (drivers, clocks, flash), real timings, the key store's hardware, physical inputs and outputs, and long runs | Raspberry Pi 5 with a TPM 2.0 module, planned | NUCLEO-C5A3ZG, planned | Pushes to main, nightly, and before a release |

Status on 2026-12-27: levels 1 to 4 run on every change, and block a merge.
The hardware bench, level 5, is planned in [architecture.md](architecture.md),
section 10.3.

```mermaid
flowchart LR
    subgraph L1["1. Static and build"]
        direction TB
        Build["Builds, fits, is clean:<br/>gcc and clang, every configuration,<br/>MEM-2's size, ABI layout,<br/>static analysis"]
    end
    subgraph L2["2. Unit"]
        direction TB
        Unit["Each module's logic:<br/>Unity on a fake PAL,<br/>coverage floors, fuzzing,<br/>sanitizers"]
    end
    subgraph L3["3. System, on the host"]
        direction TB
        X86["The client as a whole, on x86-64:<br/>Mosquitto, EMQX, faults,<br/>SoftHSM2 and swtpm"]
        ARM["The same, on arm64,<br/>without EMQX"]
    end
    subgraph L4["4. The device, emulated"]
        direction TB
        QEMU["FreeRTOS firmware<br/>in QEMU mps2-an386"]
        VM["Linux in a QEMU x86-64 VM:<br/>systemd, watchdogs, restarts,<br/>power cuts"]
    end
    subgraph L5["5. The device itself"]
        direction TB
        Nucleo["NUCLEO-C5A3ZG"]
        Pi["Raspberry Pi 5<br/>with a TPM 2.0 module"]
    end
    L1 --> L2 --> L3 --> L4 --> L5

    classDef planned stroke-dasharray: 5 5
    class Pi,Nucleo,ARM planned
```

Dashed boxes are planned. The others run on every change today.

## 2. Why: speed and realism

The levels trade speed and scale for realism. The lower a level, the
faster it gives an answer, the more often it runs, and the less it needs:
level 1 needs a compiler, and level 5 needs a bench and its boards. The
higher a level, the closer it is to a device in the field.

```mermaid
quadrantChart
    title Where each level sits (qualitative)
    x-axis Far from the device --> Close to the device
    y-axis Rare and slow --> Often and fast
    quadrant-1 Close and often
    quadrant-2 Fast feedback, far from the device
    quadrant-3 Neither
    quadrant-4 Kept for what only it shows
    L1 Static and build: [0.10, 0.92]
    L2 Unit: [0.22, 0.84]
    L3 System on the host: [0.38, 0.72]
    L4 Emulated device: [0.70, 0.64]
    L5 Hardware bench: [0.82, 0.14]
```

The positions are a judgement, not a measurement. What they show: the
emulated device (level 4) gets most of the hardware's realism at most of
the host's speed. That is why the whole application runs there on every
change, and why the bench is left with the few things it alone can show.

**A problem found high is pushed down.** When level 4 or 5 finds a problem
that a lower level could have shown, the fix comes with a test at the
lowest level that shows it. The higher level's test stays as well, but the
next regression is caught in seconds, not on the bench.

## 3. Where a check belongs

```mermaid
flowchart LR
    Q1{"Shown without<br/>running the code?"}
    Q2{"Without a network,<br/>an OS or a peer?"}
    Q3{"On the build host,<br/>with a real broker?"}
    Q4{"On the device's<br/>software, emulated?"}
    L1["1. Static and build"]
    L2["2. Unit"]
    L3["3. System"]
    L4["4. Emulated device"]
    L5["5. Hardware bench"]
    Q1 -- no --> Q2 -- no --> Q3 -- no --> Q4 -- no --> L5
    Q1 -- yes --> L1
    Q2 -- yes --> L2
    Q3 -- yes --> L3
    Q4 -- yes --> L4
```

Examples from this project:

| Check | Level | Why there |
|---|---|---|
| The core within MEM-2's 32 KiB | 1 (`size`) | The size is the build's, on the device's compiler and flags |
| The event's layout on a Cortex-M4 | 1 (`tests/abi`) | A compile-time check on the device's ABI |
| A command's reply, a malformed command refused; the limits, over hours | 2 (`test_ref_commands.c`, `test_ref_limit.c`) | Logic alone, on a clock that the test sets |
| 500 commands at once, and commands on a link that holds back each acknowledgement: the telemetry still goes, and `off` is obeyed | 3 (`test_commands.py`) | Needs the client's queue and a real broker's pace |
| A lost PINGRESP ends the connection | 3 (`test_messages.py`) | Needs a real connection, with the fault injected by the harness's proxy |
| The IDevID in a TPM's token | 3 (`tpm`), 4 (`test_tpm.py`) | tpm2-pkcs11 on a software TPM is the same token, without the Pi. Level 4 adds the kernel's driver, the unit's user and power cuts |
| Memory not growing across reconnects (MEM-4) | 4 (`test_memory.py`) | Needs the device's own heap and stacks |
| An ordered reboot, a crashed kernel reset by the watchdog, a full disk, a signed update | 4 (`tests/linux_vm`) | Needs a whole system: a kernel, systemd and the shipped unit |
| Configuration kept across a restart and a power cut, on flash (CFG-6) | 4 (`test_recon.py`) | Needs the firmware's own storage, on QEMU's emulated flash |
| The longest blocking call, such as the token's signature (EVT-4) | 5 | Only a real CPU gives real timings |
| The time to connect, split into DNS, TCP, TLS and MQTT (PERF-1) | 5 | Same |
| The board's Ethernet driver | 5 | QEMU emulates another network controller |

## 4. The same tests on every device

A test is written once and runs at every level that can run it. The
device under test is named by tiny-test-harness's DUT file, not by the
test. A test that needs something only some devices have says so with
`needs`, and is skipped elsewhere.

```mermaid
flowchart LR
    subgraph Tests
        Sys["tests/system"]
        Fw["tests/firmware"]
        Vm["tests/linux_vm"]
    end
    subgraph Linux
        X86["x86-64 container<br/>(level 3)"]
        Arm["arm64 runner<br/>(level 3)"]
        VM["boards/linux-vm<br/>(level 4)"]
        Pi["Raspberry Pi 5<br/>(level 5)"]
    end
    subgraph FreeRTOS
        QEMU["boards/mps2-an386<br/>(level 4)"]
        Nucleo["boards/nucleo-c5a3zg<br/>(level 5)"]
    end
    Sys --> X86
    Sys -.-> Arm
    Vm --> VM
    Vm -.-> Pi
    Sys -.-> Pi
    Fw --> QEMU
    Fw -.-> Nucleo
```

Solid lines run today, dashed lines are planned. On the Nucleo, the
firmware tests run unchanged, except those whose flash is a file on the
host, which are skipped ([architecture.md](architecture.md), section 10.3):

```sh
TTH_DUT=boards/nucleo-c5a3zg/dut.toml IOTC_FW=build/fw-nucleo \
  python3 -m pytest tests/firmware
```

What a level adds on top of the shared tests is only what it alone can
show: for example, the timings at level 5. The rest of the suite runs
there to show that the port behaves as the emulated device does, not to
test the logic again.

## 5. When each level runs

```mermaid
flowchart LR
    PR["Pull request"] --> Hosted["GitHub-hosted runners:<br/>levels 1 to 4,<br/>required to merge a PR"]
    Main["Push to main"] --> Hosted
    Main -.-> Bench["Hardware bench:<br/>level 5"]
    Night["Nightly"] -.-> Bench
    Hand["Started by hand,<br/>before a release"] -.-> Bench
```

- **Every pull request** runs levels 1 to 4 on GitHub's hosted runners,
  as `scripts/check.sh` (eight jobs at the same time), and must pass them
  to merge. They need no hardware, so a change never waits for the bench.
- **The bench** runs level 5 on pushes to main, nightly, and by hand
  before a release. Its result doesn't block a merge: one bench serves
  every change, and a bench that is down shouldn't stop the work.
- **The Linux VM** runs on every change too. It is x86-64, as the runners
  are, so QEMU can use their processor directly (KVM), about six times faster
  than emulating it. What it shows, the unit, reboots, watchdogs and power
  cuts, doesn't depend on the processor; what is particular to aarch64 is
  for the arm64 runner and the Raspberry Pi. It runs only the tests that
  need a whole system ([api-design.md](api-design.md), section 36).

**Never on a pull request.** The repository is public. A job on the bench
started by a pull request could run a fork's code on the Pi, inside the
owner's network. So the bench's jobs run only on pushes to main, on a
schedule, or by hand (`workflow_dispatch`), and the bench has a network
segment of its own (architecture.md, section 10.3).

## 6. Security: evidence under pressure

A device in the field faces more than the cases its developers had in
mind. The network may be hostile, a server may be compromised or
misconfigured, another device may pretend to be the cloud, and the device
runs for years. The client is built to stay safe and to stay up through
all of that, and each promise has evidence that every change keeps.

**How the client is built for it:**
- **Bounded by construction.** The core and coreMQTT allocate no memory
  (MEM-3), and Mbed TLS takes its memory from a fixed pool sized from its
  measured peak. Every buffer has a fixed size, and what doesn't fit is
  dropped and reported, not written past (MQTT-8).
- **Nothing a peer says is trusted beyond its role.** Data from the
  network is parsed by code that is fuzzed (SEC-1), messages from the
  cloud are checked against the device's own limits, and a server can't
  move the device to another host (CONN-11).
- **Refusals cost little.** A refused device waits, and waits longer each
  time (CONN-9, CONN-10), so a server can't turn the device into a
  flood, and a device the cloud has shut out costs next to nothing.
- **Secrets stay secret.** The key never leaves the token (ID-3), and the
  logs never hold a secret (LOG-4).

```mermaid
flowchart LR
    subgraph Pressures["What a device in the field faces"]
        Server["A hostile or broken<br/>MQTT server"]
        MITM["An attacker<br/>on the network"]
        Peer["Another device,<br/>or a cloned identity"]
        Data["Malformed or<br/>oversized data"]
        Time["Years of running:<br/>reconnects, churn"]
    end
    subgraph Promises["What the client promises, and the levels that show it"]
        Bounded["Stays within its memory,<br/>drops what doesn't fit<br/><i>levels 2, 3 and 4</i>"]
        Trust["Trusts only the configured<br/>server, by its certificate<br/><i>levels 2 and 3</i>"]
        Roles["Takes the cloud's messages<br/>only from the cloud<br/><i>level 3</i>"]
        Backoff["Backs off when refused,<br/>never floods<br/><i>levels 2, 3 and 4</i>"]
        Secrets["Never gives up its key<br/>or logs a secret<br/><i>levels 2 and 3</i>"]
    end
    Server --> Bounded
    Server --> Backoff
    MITM --> Trust
    MITM --> Secrets
    Peer --> Roles
    Peer --> Backoff
    Data --> Bounded
    Time --> Bounded
```

**The evidence today,** by level:

| Pressure | What is shown | Level and test |
|---|---|---|
| Malformed data from the network | The cloud's messages (registration, reconciliation, and those too large for the device), the licence, the forwarder's local leg and rules, and what the reference applications read (orders, commands, pieces of an update, and the files and stored records behind them) are fuzzed with the address and undefined behaviour sanitizers (SEC-1); the JSON reader has its own test vectors | 2: `tests/fuzz`, `test_json_vectors.c` |
| An oversized message | A full 16 KiB TLS record, injected by the harness's proxy, is decrypted and dropped as larger than the MQTT buffer, on the same connection, and the device answers the next command (MQTT-8) | 3 and 4: `test_messages.py`, `test_memory.py` |
| A hostile or broken server's packets | 42 named packets a server mustn't send, injected by the harness's proxy in a live session: acknowledgements for nothing sent, a second CONNACK, reserved types and flags, QoS 3, lengths too long, too short and in 5 bytes, a 256 MiB length, unknown and repeated properties, unset topic aliases, topics with a NUL, a wildcard or invalid UTF-8, malformed commands, and floods of 2,000 messages. Each is kept, with nothing malformed reaching the application, or closed and backed off from, or, when the packet never ends, ended by the keep-alive; then the device answers a ping and exits cleanly | 3: `test_hostile_server.py`; 4: `test_hostile.py` |
| A hostile CONNACK | Values MQTT 5 forbids (Receive Maximum 0, Maximum Packet Size 0, Maximum QoS 2), reserved flags and CONNACKs larger than the buffer end the attempt; odd but allowed limits are followed within the device's own; a Maximum Packet Size of 1 and a Maximum QoS of 0 refuse at the device what the server can't take, and keep the connection | 3: `test_hostile_server.py`; 4, those that end the attempt: `test_hostile.py` |
| A server that breaks every connection | Noise after every CONNACK for 8 s: no loop, each attempt waits its backoff, and with MQTT 3.1.1 the early closes count as refused (R-17) | 3: `test_hostile_server.py` |
| A server whose packets are mutated at random | For 6 s of a live session with commands flowing, a third of the server's packets are changed by the harness's proxy: bits flipped, bodies cut or lengthened, lengths broken, packets repeated, CONNACKs and acknowledgements included. Each change comes from a seed, and the journal keeps the bytes before and after, so a failure replays. The device doesn't crash or leak, reconnects no faster than its backoff, and answers once the server is honest again. Four seeds on every change, for each MQTT version; 60 new ones each night on the sanitizer builds | 3: `test_hostile_server.py`; `scripts/check.sh hostile`, the workflow `nightly`; 4, two seeds: `test_hostile.py` |
| A server that stalls or trickles | One byte at a time, each its own TLS record, is still served; a TLS handshake the server never answers ends at the TLS deadline, a CONNACK that stops after two bytes at the CONNACK timeout, and a packet that stops after three bytes at the keep-alive, with the connection held open (CONN-4) | 3: `test_hostile_server.py`; 4: `test_hostile.py` |
| All of that, in a device's memory | The Cortex-M4 firmware, with its own network stack, takes the same packets one after the other in one run, without a fault, a full heap or an overflowed stack, each of which would end it with a code of its own. Mbed TLS's pool peaks at 27,648 of 36,864 bytes and the client task's stack at 2,644 of 6,144, the same in every one of these runs (2026-12-22), and the measurement firmware shows that no connection leaves memory behind (MEM-4) | 4: `test_hostile.py`; `scripts/memory.sh firmware` |
| A server that tries to move the device | A DISCONNECT with a Server Reference to `evil.test` is reported and not followed (CONN-11) | 3: `test_connection.py` |
| A server that refuses, kicks or limits the device | Every CONNACK and DISCONNECT refusal code has its delay, checked against a table written apart from the code; a kick is retried at once and a refusal after it waits, and a refused device waits longer each time, one whose certificate is revoked too (CONN-9, CONN-10) | 2: `test_resume.c`; 3: `test_authorization.py`, `test_connection.py` |
| A server that stops answering | A lost PINGRESP ends the connection; a lost PUBACK is resent with DUP; a broker that is gone is backed off from and reconnected to | 3: `test_messages.py`, `test_connection.py` |
| A server the device shouldn't trust | An untrusted CA, a certificate for a client rather than a server, an impostor root with the right name, a wildcard over two labels, and an expired certificate are all refused; the ClientHello offers only TLS 1.2 and 1.3 with ECDHE and AEAD suites | 2: `test_tls.c`; 3: `test_security.py`, `test_connection.py` |
| Another device posing as the cloud | Its forged acknowledgement, even with the right request ID, and its forged configuration never reach this device, and it reads none of this device's topics | 3: `test_security.py`, `test_messages.py` |
| Two devices with one identity | Each waits the refused delay, so they don't take the session from each other in a fast loop; with MQTT 3.1.1, connections closed early count as refused (R-17) | 2: `test_resume.c` |
| Attempts on the key | Through whole handshakes, the token is opened read-only, the key only signs, and calls that would write to the token or export a key are refused and counted (ID-3, ID-4) | 2: `p11_watch.c`, `test_token.c`; 3: `test_security.py` |
| Secrets in the logs | The harness's journal knows the secrets and marks any record that held one: neither the proxy's credentials, nor the token's PIN, nor the local broker's password, nor a payload reaches anything the device writes (LOG-4) | 3: `test_connection.py`, `test_forwarder.py` |
| Resource leaks over time | 1,000 dropped connections leave Mbed TLS's pool, its peak and FreeRTOS's heap as they were after the second (MEM-4); opening the identity 200 times stays within the fixed pool | 2: `test_identity.c`; 4: `test_memory.py` |
| Memory errors, leaks and undefined behaviour | Every unit test, and the whole system suite for both MQTT versions and the forwarder, run again on builds with the address, leak and undefined behaviour sanitizers. A report about the device, at any point or at its exit, fails the test that ran it. Their first run found two faults, both fixed: Mbed TLS's pool misaligned on 64-bit devices (upstream-issues.md, UP-16), and the token library called through the wrong function type | 2 and 3: `scripts/check.sh sanitizers`, CI's job `sanitizers` |
| A lost or copied device's disk | With another device's TPM, or none, the token doesn't open and nothing connects. Root on the device can't erase the identity | 4: `tests/linux_vm/test_tpm.py` |
| Power cuts that lock the TPM | After ten cuts and a crashed kernel the device still registers, set up as the maintenance guide says. A TPM that is locked is named in the log, and heals by itself | 4: `tests/linux_vm/test_tpm.py` |
| A power cut in the middle of a write | At every flash operation, the device comes back to what the cloud wants (CFG-6); on Linux, cuts around an order and while the configuration changes | 4: `test_recon.py`, `tests/linux_vm` |
| A device in a very bad state | A hung program is started again, a crashed kernel and a reboot that hangs are ended by the hardware watchdog, and neither a full disk, a lost data partition nor a hung D-Bus prevents the ordered reboot and the next connection | 4: `tests/linux_vm` |
| An update that goes wrong | Foreign, expired, too old or other software than ordered is refused. After a power cut, a stuck installation or a version that can't connect, the old system runs, byte for byte as built. With the boot loader's state damaged, a system starts, and can be updated. The firmware likewise, also when a version hangs at once or crashes, pieces of the download are lost or wrong, or storage refuses every write | 4: `tests/linux_vm/test_update.py`; `tests/firmware/test_update.py`, `test_update_trial.py`, `test_bootloader.py` |
| A CA whose key was stolen | The firmware believes a false cloud of that CA until an update drops it, and never after, whatever its settings say. A version whose CAs don't fit the cloud goes back by itself | 4: `tests/firmware/test_image_cas.py` |
| A cloud that falls silent for days | The device connects again, restarts its services, then itself, ever more seldom: 27 times in a simulated year. A held or refused device never does, nor one whose monitor is off. If the count can't be stored, it waits the longest time | 2: `test_ref_monitor.c`; 3: `test_monitor.py`; 4: `tests/linux_vm/test_monitor.py`, `tests/firmware/test_monitor.py` |

**Not covered, by decision:** a revoked server certificate. The client
doesn't check for one (TLS-11); it refuses an expired one, which is why
the cloud's certificates should be short-lived
([cloud-guide.md](cloud-guide.md), section 2).

**The evidence doesn't erode unnoticed.** Every pull request's evidence
pack flags a gate it weakens: a test removed or skipped, a coverage floor
lowered, a warning suppressed, a compiler or sanitizer flag dropped, or a
check removed. The pull request must explain each flag, and in the
process area the owner must acknowledge it, or the merge is blocked
([maintaining.md](maintaining.md), section 3).

## 7. Physical inputs and outputs

A real device reads sensors and drives outputs. Those are tested at every
level, not only on the bench, by keeping them behind a small interface in
the application, as the platform layer keeps the network, clock and
random numbers:

- **A simulated implementation** for levels 3 and 4: deterministic
  readings, so a test can check exact values in the telemetry.
- **The real one** for level 5: on the Nucleo, the chip's temperature
  sensor and voltage reference, a button and an LED; on the Pi, its
  temperature and a GPIO.

**The bench drives the board's pins itself.** Jumper wires between the
Pi's GPIO header and the Nucleo's pins let a test press the board's
"button" and read its "LED", with no one at the bench. A test raises the
Pi's pin and waits for the button's message at the broker, or sends the
LED command and reads the pin back. That checks the whole path, from the
pin through the firmware, the network and the cloud and back.

The reference applications have the interface
([app/ref_io.h](../app/ref_io.h)) and its simulated implementation, with
a button and an LED too, tested at levels 2 to 4
([api-design.md](api-design.md), section 34). The boards' own
implementations come with the boards.

## 8. For integrators

The same strategy fits a product built on the client:

1. **Keep the hardware behind interfaces** with simulated implementations:
   the client's platform layer for the network, clock, random numbers and
   storage; your own for sensors and actuators.
2. **Test the application's behaviour at level 3,** on the build host,
   with tiny-test-harness against a real broker and your cloud's handlers.
   This is where most of the tests belong.
3. **Emulate the device at level 4** if QEMU has a machine for your core,
   or run its build for an emulated board with the same RTOS and network
   stack. A DUT file names the device, so the tests don't change.
4. **Test the product's own promises under pressure** at levels 2 and 3:
   fuzz what it parses, and run its system tests against a hostile or
   broken server, with the sanitizers on, as section 6 does for the
   client.
5. **Spend board time on what only the board shows:** its drivers, real
   timings, the key store's hardware, physical inputs and outputs, power
   loss, and long runs.
6. **Wire the bench so it needs no one:** flashing, reset and the serial
   log over the debugger's USB cable, inputs and outputs looped back to
   the bench's own pins, and power cycling through a switchable USB hub.

How this project's bench is built is in [architecture.md](architecture.md),
section 10.3, and how the tests use tiny-test-harness in
[requirements.md](requirements.md), section 8.
