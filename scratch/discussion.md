# Discussion Answers

## Starting Point: Ping RTT

The first ping has an RTT of 14.198 ms, while the later pings are around 0.08–0.09 ms. The PCAP timestamps help explain the difference.

The first ping is sent at 1.000 s, but n0's ARP request does not leave until 1.006000 s. This adds about 6 ms before the ARP exchange even begins. The ARP request and reply take about 0.06 ms. When the echo request reaches n1, n1 also needs n0's MAC address, so it sends another ARP request at 1.014128 s. This adds about 8.07 ms. After that, the remaining trip takes only about 0.07 ms.

The main reason for the first ping's higher RTT is therefore the random delay before the ARP requests, rather than the actual network transmission time. In ns-3, this delay is controlled by `RequestJitter`, which is randomly selected between 0 and 10 ms. Since the simulation uses a fixed random seed, the same run produces the same result.

After ARP has been resolved, the RTT is much lower. The round trip crosses four channel segments. Each segment adds 8 µs of propagation delay and around 11.4 µs of serialization delay for a 114-byte frame at 80 Mbps. This gives an RTT of roughly 78 µs, which is close to the measured value. Increasing the payload from 72 to 96 bytes adds only a small amount of serialization time, so the RTT changes slightly.

## (a) Static Routing and File Transfer

### Why TCP data and ACKs take different routes

The forward and return routes are different because the routers use their own routing tables to decide where to send each packet.

TCP data travels from Host A through R1, R3, R5, and R6 before reaching Host B. The ACKs return through R6, R4, R2, and R1. TCP does not require data and ACK packets to follow the same route; it only requires the acknowledgements to reach the sender.

The router packet counts support this. In the 64 MiB run, each of R1, R3, R5, and R6 forwards 46,346 data packets. In the return direction, each of R6, R4, R2, and R1 forwards 23,176 ACK packets. This is approximately two data segments for every ACK, which is consistent with delayed acknowledgements.

The ACKs have an average delay of about 12.1 ms, mainly due to propagation across the three core links. The data packets have an average delay of 23.7 ms. Their additional delay comes from queueing and serialization at the 30 Mbps core links, where the larger data segments have to wait for transmission.

### Comparing the 64 MiB and 48 MiB transfers

Both runs successfully deliver the complete file. The 64 MiB run receives 67,108,864 bytes, while the 48 MiB run receives 50,331,648 bytes. Their throughputs are very close: 29.75 Mbps and 29.68 Mbps. Both have an average delay of about 23.7 ms and no packet loss.

The throughput is close to the 30 Mbps core-link rate, which shows that the link is the main limitation. The TCP buffers are 128 KiB. Using an RTT of about 24 ms, the approximate window throughput is 128 KiB / 24 ms, or about 44 Mbps. This is higher than the core-link rate, so the buffer size should not prevent TCP from keeping the link busy.

Since the 48 MiB file is 25% smaller, it should take about 25% less time to transfer. Based on the measured throughput, the estimated transfer times are around 18 seconds for 64 MiB and 14 seconds for 48 MiB. These are estimates, not recorded completion times.

## (b) OLSR Dynamic Routing

### OLSR convergence and route changes

OLSR detects a failed link when it stops receiving HELLO messages from a neighbour. In this setup, HELLO messages are sent every 2 seconds, and a neighbour is removed after 6 seconds without a HELLO message. Topology information remains valid for 15 seconds after the last TC message.

The routing-table snapshots show how R1's route to LAN B changes:

- At 16 s, before the failure, R1 reaches LAN B through R2, using the shorter path.
- In the baseline run, the R2–R4 link fails at 20 s. By 28 s, R1 has changed its route to use R3 instead.
- When the link is restored at 32 s, the route is back through R2 by 40 s.
- When R1–R2 fails at 50 s, the 58 s snapshot shows R1 using R3.

In the comparison run, the first failure is moved to 24 s. At 28 s, the routing table still shows the old route through R2. This means OLSR has not yet removed the failed neighbour, so packets can continue to be sent along the broken path and be lost until the routing information is updated.

The routing change and the recovery of the TCP transfer do not happen at exactly the same time. In the 24 s run, the sink shows no progress from 24 s to 30 s, and the transfer begins progressing again at around 32 s. The available logs do not show exactly which route carried the packets between 30 s and 32 s.

### Throughput in the delayed-failure run

The two runs also differ in when the TCP transfer actually starts. In the baseline, the first data arrives at around 47–48 s. The initial SYN packets were sent before OLSR had converged, so TCP retransmitted them with increasing delays. As a result, the failure at 20 s happens before data transfer has started.

In the 24 s run, data starts arriving at around 23 s. The failure therefore interrupts an active transfer and causes the temporary pause described above. The packet-loss count is 70 packets in the baseline and 150 packets in the delayed-failure run.

The 24 s run finishes at 118 s, while the baseline finishes at 134 s. This does not mean the later failure improved performance: the transfer in the 24 s run started about 24 seconds earlier.

FlowMonitor calculates throughput from the first transmission, which includes the SYN at 1.2 s, until the last reception. This means the time before the actual file transfer begins is included in the average. The baseline averages about 17 Mbps during its active transfer period, while the 24 s run averages about 16 Mbps. Both results are below the 20 Mbps core-link rate because the transfer includes pauses and recovery time.

## (c) OSPF-like Routing and Link Failure

### Comparing the preferred and fallback paths

With a fast-link metric of 2, the preferred path through R3, R5, and R6 has a total cost of 8 (four links × 2). The alternative path through R2 and R4 has a cost of 27 (three links × 9). Since the fast path has the lower total cost, Global Routing selects it even though it has more hops.

The sink progress confirms the route changes during the failure:

- Before the failure, from 16–18 s, about 6.21 MB arrives in 2 seconds, giving a throughput of approximately 24.8 Mbps.
- During the failure, from 18–20 s, about 4.74 MB arrives in 2 seconds, or approximately 19.0 Mbps. Traffic is using the slower 20 Mbps path.
- After the link is restored, from 44–46 s, about 5.99 MB arrives in 2 seconds, giving approximately 23.9 Mbps on the fast path again.

Although the fast path has a 60 Mbps link rate, the measured throughput is only around 24–25 Mbps. The calculated round-trip time is about 40 ms. With a 128 KiB TCP buffer, the approximate window limit is 26 Mbps, which is close to the measured throughput.

When the fast-link metric is changed to 8, the fast path's total cost becomes 32. This is now higher than the slow path's cost of 27, so traffic uses the slow path from the beginning. The failure at 18 s does not affect the transfer because it is on the unused fast path. Throughput remains around 19 Mbps before and after the failure.

With this metric setting, the transfer finishes at around 130–132 s. Therefore, the simulation needs to run longer than the assignment's original 115-second stop time to receive the complete 300 MiB file. At 115 s, the receiver has received 273,971,736 of the required 314,572,800 bytes.

This comparison shows that the selected route depends on the total interface metric, not simply on the number of hops.

## (d) ARP and IP Fragmentation

### Fragmentation at each MTU

A fragment can carry up to the MTU minus the 20-byte IPv4 header. The fragment data size must also be a multiple of 8 bytes, except for the final fragment. For a 3000-byte UDP payload, the UDP datagram is 3008 bytes after adding the UDP header, and the complete IP packet is 3028 bytes after adding the IPv4 header.

**Request: Host A to Host B**

- On LAN A, the MTU is 4000 bytes, so the 3028-byte IP packet fits and is not fragmented.
- At R1, the packet reaches Core 1, which has an MTU of 1400 bytes. The maximum fragment data size is 1376 bytes. The packet is split into three fragments with total sizes of 1396, 1396, and 276 bytes. Their offsets are 0, 1376, and 2752.
- At R2, the fragments reach Core 2, which has an MTU of 900 bytes. The maximum fragment data size is 880 bytes. The fragments are split further, producing five fragments with total sizes of 900, 516, 900, 516, and 276 bytes. Their offsets are 0, 880, 1376, 2256, and 2752.

R2 fragments the packets again without first reassembling the original datagram. This is why the request is fragmented at both R1 and R2.

**Reply: Host B to Host A**

- At R3, the reply enters Core 2, where the 3008-byte UDP datagram payload is divided into four IP fragments. Their total sizes are 900, 900, 900, and 388 bytes, with offsets of 0, 880, 1760, and 2640.
- At R2, these fragments enter Core 1. Since each is already smaller than the 1400-byte MTU, they pass through unchanged.
- At R1, the LAN A MTU is large enough for the fragments, so they pass through unchanged and Host A reassembles the original datagram.

The request is therefore fragmented twice, while the reply is fragmented once. The reply is fragmented at the first link where it encounters an MTU that is too small.

For the 600-byte UDP payload, the full IP packet is 628 bytes. This is smaller than the smallest MTU of 900 bytes, so no fragmentation is needed. The captures show that all five datagrams arrive.

### ARP queue behaviour

In the 3000-byte run, ns-3's default ARP pending queue can hold only three packets. When the fragments reach R3 while it is resolving Host B's MAC address, the queue overflows and two fragments are dropped. As a result, the first datagram cannot be reassembled, and Host B receives only four of the five datagrams.

Increasing the ARP queue limit to 10 prevents these drops. This behaviour comes from ns-3's ARP queue implementation; it is separate from the IP fragmentation process.

### IP identification field

The IP identification field is 0 in the captured fragments. The captures therefore show the fragments using their offsets and MF flags, rather than different identification values, to describe their fragment positions. The reason ns-3 leaves the identification field at 0 was not investigated.

## Implementation Notes

A few implementation details are worth mentioning because they affect how the assignment was completed:

- **OLSR host-network announcements:** R1 and R4 use `AddHostNetworkAssociation` to advertise their LAN networks. OLSR advertises router interface addresses, so these announcements are needed for routers to reach the hosts behind R1 and R4. The hosts still use the static default routes required by the assignment.
- **Host default routes:** The end hosts use the default routes specified in the assignment. These are separate from the routes learned by OLSR.
- **Part (c) routing protocol:** Standard ns-3 does not include a built-in OSPF module. Therefore, `Ipv4GlobalRouting` is used as the OSPF-like shortest-path baseline, as suggested by the assignment. It selects routes using the configured metrics, but it is not a full OSPF implementation.
- **Part (d) core-link delay:** The assignment specifies the core-link MTUs but does not give a core-link delay. A delay of 1 ms was used.
- **Part (c), metric 8 stop time:** The stop time was extended to 200 seconds so the transfer could finish. The file completes at around 130–132 seconds.