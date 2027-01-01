# Benchmarks

Five WebSocket servers in seven setups, on rented machines: one makes the traffic, the others run one server at a time. Measured on 31 December 2026 with BloodSocket 0.1.0.

| Here | What it is |
|---|---|
| [`results/network.csv`](results/network.csv) | The numbers of this page |
| [`results/network/`](results/network) | Raw data, two files for each of the 56 runs, and [the log](results/network/runs.log) |
| [`network/`](network) | The programs that made them, to run them again |
| [`docker-memory.sh`](docker-memory.sh) | What a container is charged for, on your own machine |

## Results

One event at a time goes to every client of a channel, over TLS 1.3. The time is from the publication to the last client that has received and checked it.

**100,000 clients**

| Server | Median | p99 | CPU per event | Memory | Per connection |
|---|---:|---:|---:|---:|---:|
| **BloodSocket, io_uring** | 330 ms | 342 ms | 2.49 s | 867 MiB | 8.9 KiB |
| µWebSockets.js 20.72.0 | 332 ms | 347 ms | 2.59 s | 961 MiB | 9.8 KiB |
| **BloodSocket, as in Docker** | 353 ms | 373 ms | 2.68 s | 865 MiB | 8.9 KiB |
| **BloodSocket, without kernel TLS** | 384 ms | 397 ms | 2.93 s | 2,535 MiB | 26.0 KiB |
| Sockudo 5.3.0 | 504 ms | 531 ms | 3.51 s | 6,189 MiB | 63.4 KiB |
| Socket.IO 4.8.4 | 620 ms | 656 ms | 4.95 s | 6,988 MiB | 71.6 KiB |
| Laravel Reverb 1.15.0 | 623 ms | 832 ms | 5.04 s | 7,556 MiB | 77.4 KiB |

**10,000 clients**

| Server | Median | p99 | CPU per event | Memory | Per connection |
|---|---:|---:|---:|---:|---:|
| **BloodSocket, io_uring** | 37 ms | 45 ms | 0.25 s | 112 MiB | 11.5 KiB |
| µWebSockets.js 20.72.0 | 37 ms | 46 ms | 0.25 s | 259 MiB | 26.5 KiB |
| **BloodSocket, as in Docker** | 40 ms | 50 ms | 0.27 s | 108 MiB | 11.0 KiB |
| **BloodSocket, without kernel TLS** | 44 ms | 51 ms | 0.30 s | 280 MiB | 28.7 KiB |
| Sockudo 5.3.0 | 49 ms | 53 ms | 0.34 s | 781 MiB | 80.0 KiB |
| Socket.IO 4.8.4 | 63 ms | 87 ms | 0.51 s | 1,258 MiB | 128.8 KiB |
| Laravel Reverb 1.15.0 | 65 ms | 73 ms | 0.49 s | 1,088 MiB | 111.5 KiB |

Every number is the average of four runs, two on each server. At 100,000 clients a run has 100 events, at 10,000 it has 50. Memory is what the whole machine lost, kernel included.

### What they say

- **BloodSocket and µWebSockets.js are equally fast.** The gap is under 1%, and the two machines alone differ by about 10%. With 100,000 clients the memory is close too.
- **Against Laravel Reverb**, the Docker setup takes 57% of the time, about half the CPU and a ninth of the memory. With 10,000 clients it takes a tenth of the memory.
- **Against Sockudo**, it takes 70% of the time and a seventh of the memory. Without kernel TLS the lead is smaller, and with 10,000 clients Sockudo was faster in one of the four runs.
- **With 10,000 clients nobody would notice the difference in speed.** Memory is what changes.

### What they do not say

- One channel, one event at a time, short messages, clients that are always reading. An application with many channels and few clients in each is another test.
- µWebSockets.js and Socket.IO have protocols of their own. They receive the event on a connection that is already open, the three Pusher servers through a signed HTTPS request. Their processes talk through a small adapter written for this test.
- Every server chose its own TLS cipher: AES-256 for Socket.IO and Reverb, AES-128 for the others. AES-256 costs a little more CPU.
- Reverb runs eight processes with Redis, because one process alone would use one CPU. Redis counts in its memory and CPU.
- The network is the private one of a data centre, with 0.4 ms of latency. The internet adds its own.

## Memory: two ways to count

Linux charges a container for less than BloodSocket really uses. With 100,000 clients the container is charged for about 455 MiB, and the machine loses 865: part of what kernel TLS and the network allocate is charged to nobody. [The kernel's own counters](results/network/checks/kernel-memory.txt) show where it goes.

The tables above give the second number, counted the same way for everyone. For 100,000 clients, plan for 1 GB in both places. A limit of 512 MB held them in the test below, but it leaves little room for a peak, such as when they all leave at once.

`docker-memory.sh` measures what the container is charged for, on any machine with Docker and the `tls` module:

| Clients | Setup | Charged | Peak | Per connection |
|---:|---|---:|---:|---:|
| 100,000 | Compact, container limited to 512 MB | 432 MiB | 438 MiB | 4.3 KiB |
| 10,000 | Compact | 52 MiB | 54 MiB | 4.5 KiB |
| 10,000 | `BS_COMPACT=0`, TLS in OpenSSL | 300 MiB | 302 MiB | 29.8 KiB |

```bash
bash benchmarks/docker-memory.sh 100000 --memory 512m --memory-swap 512m
```

Three runs each, highest peak shown; raw output in [`docker-memory.log`](results/raw/docker-memory.log), where the script is still called `container.sh`. The 100,000-client run needs about 3 GiB of free RAM for the clients.

## Method

**Machines.** Scaleway, Milan. Two identical servers with 8 virtual CPUs and 32 GB (POP2-8C-32G) for the programs under test, one with 16 CPUs and 64 GB for the traffic, all AMD EPYC 7543. Debian 13.8, kernel 6.12.122-1, OpenSSL 3.5.10, Node 26.15.1, PHP 8.4.29, Redis 8.0.2. About 10 Gbit/s between them.

**Order.** Every server runs alone, with as many processes or threads as there are CPUs. Each machine goes through the list once forwards and once backwards, so neither the machine nor the order favours anyone.

**What is checked.** The generator compares every byte that every client receives, and at the end each connection must answer a ping. The first event of a run is a warm-up and is not counted.

**What is counted.** CPU comes from the control group of the server, with everything it starts, and memory from the machine's own counters. The page cache is emptied before each start.

**Is the generator fast enough?** Yes. With 12 CPUs instead of 16 its times change by about 1% ([data](results/network/checks)).

**What went wrong.** The first run of Socket.IO stopped at event 45: the generator's publishing connection did not answer the server's pings. The fault was in the generator. That run was repeated after the others, and [its data](results/network/checks/failed-socketio-100000-a-forward.csv) is kept.

**The variants of BloodSocket.** All of them use the compact profile and one worker per CPU, `BS_WORKERS=8`. The Docker image starts 4 unless you change it. *io_uring* is the fastest and needs a system that allows it, which Docker does not by default. *As in Docker* has the other settings of the image, with [kernel TLS](../docs/deployment.md#kernel-tls), and runs without a container around it. *Without kernel TLS* is the same with `BS_KTLS=off`.

## Run it again

You need a [Scaleway](https://www.scaleway.com) account, its `scw` command and Go 1.25. The three machines cost a little over one euro per hour, and are billed until you delete them.

```bash
cd benchmarks/network
bash scaleway.sh up        # creates the machines and prints their addresses
bash scaleway.sh down      # deletes them and lists whatever is left
```

In between, prepare the folder and copy it to `/opt/bench` on each machine:

1. Run `CGO_ENABLED=0 go build load.go`.
2. Make the secret that all of them share: `echo "BS_APP_SECRET=$(openssl rand -hex 32)" > env`.
3. Put the project's `bin/` and `scripts/` in a folder named `bloodsocket/`.

Then run `bash setup.sh target ADDRESS` on the servers, with their private address, and `bash setup.sh generator` on the generator. From there, `series.sh` runs the tests. Each file explains its arguments in its first lines. Any three Debian 13 machines on a private network will do.

`node summarize.cjs` checks every run and writes `results/network.csv` again.
