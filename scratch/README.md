# CSCE 3312 – ns-3 Network Simulation Assignment

## Links

- **Source code (GitHub, public):** https://github.com/MarinaNazeh/csce3312-ns3-assignment
- **part (c) source on Ideone (public):** https://ideone.com/yaKULx
  The Ideone paste shows a compilation error because Ideone does not have ns-3 headers. It is included as the source-code link the assignment asks for. The simulation was built and run with ns-3.42.


## Run commands

The source files should be copied into `<ns-3>/scratch/`. Run the commands from the ns-3 root directory using ns-3.42.

```bash
./ns3 run "scratch/lan-ping --payload=72 --stop=11"
./ns3 run "scratch/lan-ping --payload=96 --stop=11"

./ns3 run "scratch/q2c --maxMiB=64 --stop=45"
./ns3 run "scratch/q2c --maxMiB=48 --stop=45"

./ns3 run "scratch/part3_olsr"                 # baseline: first failure at 20 s
./ns3 run "scratch/part3_olsr --fail1=24"      # comparison: first failure moved to 24 s

./ns3 run "scratch/q4_ospf_failure --fastMetric=2"   # baseline
./ns3 run "scratch/q4_ospf_failure --fastMetric=8 --stop=200"

./ns3 run "scratch/finalquestion --packetSize=3000"
./ns3 run "scratch/finalquestion --packetSize=600"
```

The PCAP and ASCII outputs for part (d) are written to the ns-3 root directory with the prefix `finalq-`. Fragments can be inspected using a command such as:

```bash
tcpdump -vvv -r finalq-core2-3000B-<node>-<dev>.pcap
```

## Fragmentation analysis for part (d)

A UDP datagram with a 3000-byte payload contains an additional 8-byte UDP header, giving an IP payload of 3008 bytes. Adding the 20-byte IPv4 header gives a total IP packet size of 3028 bytes.

Fragment data must be a multiple of 8 bytes and cannot exceed the MTU minus the 20-byte IPv4 header.

### Forward path: Host A to Host B

- **LAN A (MTU 4000):** The 3028-byte packet fits, so no fragmentation is needed.
- **R1 to Core 1 (MTU 1400):** The maximum fragment data size is 1376 bytes. The packet is divided into three fragments:
  - Data sizes: 1376 bytes (offset 0, MF=1), 1376 bytes (offset 1376, MF=1), and 256 bytes (offset 2752, MF=0).
  - Total IP packet sizes: 1396, 1396, and 276 bytes.
- **R2 to Core 2 (MTU 900):** The maximum fragment data size is 880 bytes. R2 fragments the first two Core 1 fragments again, while the final 256-byte fragment passes through unchanged. This produces five fragments:
  - From the 1376-byte fragment at offset 0: 880 bytes (offset 0, MF=1) and 496 bytes (offset 880, MF=1).
  - From the 1376-byte fragment at offset 1376: 880 bytes (offset 1376, MF=1) and 496 bytes (offset 2256, MF=1).
  - The 256-byte fragment at offset 2752 remains unchanged (MF=0).
  - Total IP packet sizes: 900, 516, 900, 516, and 276 bytes. The fragment data adds up to 3008 bytes.

### Return path: Host B to Host A

- **R3 to Core 2 (MTU 900):** The reply is divided into four fragments:
  - Data sizes: 880 bytes (offset 0, MF=1), 880 bytes (offset 880, MF=1), 880 bytes (offset 1760, MF=1), and 368 bytes (offset 2640, MF=0).
  - Total IP packet sizes: 900, 900, 900, and 388 bytes.
- **R2 to Core 1 (MTU 1400):** All four fragments are smaller than the MTU, so they pass through unchanged.
- **R1 to LAN A (MTU 4000):** The fragments pass through unchanged, and Host A reassembles the original datagram.

The request is fragmented at both R1 and R2. The reply is fragmented only once, at R3 on Core 2.

For the 600-byte UDP payload, the complete IP packet is 628 bytes, which is smaller than the smallest MTU of 900 bytes. Therefore, no fragmentation is needed.

## Path costs for part (c)

The route is selected based on the sum of the core-link metrics:

- Slow path, R1–R2–R4–R7: 3 × 9 = **27**.
- Fast path, R1–R3–R5–R6–R7: 4 × 2 = **8**. This path is preferred when the fast-link metric is 2.
- When all fast-core metrics are changed to 8, the fast path costs 4 × 8 = **32**, which is greater than 27. The slow path is then preferred, and the R3–R5 failure does not change the selected route.

For the metric 8 run, the simulation stop time was extended to **200 seconds**. The transfer completes at approximately **132 seconds**.

## Notes and limitations

- Standard ns-3 does not include an OSPF module. The `q4_ospf_failure.cc` implementation uses `Ipv4GlobalRouting` as an OSPF-like shortest-path baseline, as suggested by the assignment.
- Part (b) uses `AddHostNetworkAssociation` on R1 and R4 so OLSR can advertise the host LANs. This is an OLSR configuration option; routes are not manually installed or recomputed. The hosts use only the default routes required by the assignment.
- Part (b) uses a two-way receive-error model on the specified links. A drop-all `RateErrorModel` is applied at both ends, so OLSR detects the failures through HELLO timeouts.
- Part (c) brings both ends of the failed link down and calls `Ipv4GlobalRoutingHelper::RecomputeRoutingTables()` after the link-down and link-up events.
- The assignment does not specify the CSMA delay for part (d), so 8 µs was used for the LANs. It also does not specify the core-link propagation delay, so 1 ms was used.
- The remaining submission items are the public source-code links, terminal screenshots, and the ns-3 version output from the runs. Ideone cannot compile ns-3 code, so it can only be used to host the source code.

## Results

| Run | Outcome |
|---|---|
| `lan-ping`, 72 B | 13 echoes, 0% loss. First RTT: 14.198 ms (includes ARP resolution); later RTTs: about 0.08 ms. |
| `lan-ping`, 96 B | Same pattern: first RTT 14.208 ms (ARP), then about 0.089 ms. The payload change has little effect on RTT. |
| `q2c`, MaxBytes 64 MiB | BytesReceived = 67,108,864 (complete). Throughput: 29.75 Mbps; average delay: 23.7 ms; 0 lost packets. |
| `q2c`, MaxBytes 48 MiB | BytesReceived = 50,331,648 (complete). Throughput: 29.6781 Mbps; average delay: 23.7172 ms; 0 lost packets (0%). |
| `part3_olsr`, baseline (first failure at 20 s) | BytesReceived = 188,743,680 (complete by the 140 s stop time). Throughput: 11.95 Mbps; average delay: 42.2 ms; 70 packets lost. |
| `part3_olsr`, first failure at 24 s | Transfer completes. Throughput: 13.60 Mbps; average delay: 41.0 ms; 150 packets lost. |
| `q4`, fast metric 2 | BytesReceived = 314,572,800 (complete). Throughput: 24.37 Mbps; average delay: 24.6 ms; 12 packets lost (0.006%). |
| `q4`, fast metric 8, stop time 200 s | Transfer completes at about 132 s. Throughput: 19.95 Mbps over the run; average delay: 38.6 ms; 0 lost packets. The slow path carries all data. |
| `q4`, fast metric 8, stop time 115 s | Transfer is incomplete: 273,971,736 of 314,572,800 bytes received. A stop time of about 132 s is needed. |
| `finalquestion`, 3000 B, ARP queue 10 | All five datagrams are delivered in both directions. |
| `finalquestion`, 3000 B, ARP queue 3 (ns-3 default) | Four of the five datagrams are delivered. Fragments from the first datagram are dropped. |
| `finalquestion`, 600 B | All five datagrams are delivered, with no fragmentation. |

The PCAP captures show the expected fragmentation patterns. Requests have IP packet sizes of 1396, 1396, and 276 bytes on Core 1, followed by 900, 516, 900, 516, and 276 bytes on Core 2. Replies have sizes of 900, 900, 900, and 388 bytes on Core 2, and pass unchanged over Core 1. ARP request and reply pairs are present on both LANs.

## Issues found and fixed

1. **OLSR routers had no connected routes.** Using only OLSR in the routing list removed ns-3's default static protocol. The routers then had no route to their own LANs, so packets could not reach Host B. This was fixed by adding `Ipv4StaticRoutingHelper` at priority 0 to the routing list in `part3_olsr.cc`.
2. **ARP pending queue overflow.** The default `ArpCache::PendingQueueSize` in ns-3 is 3. At R3, the five fragments of the first 3000-byte datagram arrive before ARP resolution for Host B is complete. Two fragments are dropped, so the datagram is lost. `finalquestion.cc` sets the queue size to 10 by default; using `--arpQueue=3` reproduces the loss.
3. **Failure timing and TCP start time.** The sender starts at 1.2 s, but OLSR has not converged yet, so the first SYN succeeds only after several TCP SYN retries. In the baseline run, with the first failure at 20 s, data does not arrive until about 46 s. The failure therefore happens before data transfer begins. In the comparison run, with the first failure at 24 s, data starts arriving at about 23 s and pauses until the route recovers around 32 s. At 28 s, R1's OLSR table still points to R2; by 58 s, it shows the route through R3.

## Files included for the write-up

- `discussion.md` in `scratch/`: discussion answers for parts (a) to (d), the ping RTT, and the IP identification note.
- `results/part-a-topology.svg`: labelled topology diagram for part (a), showing the forward and return paths.
- `results/pcap/ping72/` and `results/pcap/ping96/`: PCAP files for the two ping payload sizes.
- `results/pcap/frag3000/` and `results/pcap/frag600/`: PCAP files and routing snapshots for both UDP payload sizes, across all four links.