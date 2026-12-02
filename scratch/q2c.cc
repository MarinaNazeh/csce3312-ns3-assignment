// Part (a): Static routing and TCP file transfer over two CSMA LANs and six routers.
//
//  LAN A 10.22.1.0/24 : R1 = 10.22.1.1, Host A = 10.22.1.2   (CSMA 80 Mbps, 8 us, via bridged switch)
//  LAN B 10.22.6.0/24 : R6 = 10.22.6.1, Host B = 10.22.6.2   (CSMA 80 Mbps, 8 us, via bridged switch)
//  Core links: PointToPoint 30 Mbps, 4 ms
//  Preferred forward path : Host A -> R1 -> R3 -> R5 -> R6 -> Host B
//  Return (ACK) path      : Host B -> R6 -> R4 -> R2 -> R1 -> Host A
//
// Run:  ./ns3 run "scratch/q2c --maxMiB=64"
//       ./ns3 run "scratch/q2c --maxMiB=48"

#include "ns3/applications-module.h"
#include "ns3/bridge-module.h"
#include "ns3/core-module.h"
#include "ns3/csma-module.h"
#include "ns3/flow-monitor-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"

#include <map>
#include <utility>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("Q2c");

static std::map<uint32_t, std::string> g_label;                    // node id -> "R1".."R6"
static std::map<std::pair<std::string, std::string>, uint64_t> g_fwd; // (router, direction) -> packets

static void
AssignIp(Ptr<NetDevice> dev, const char* addr, const char* mask)
{
    Ptr<Ipv4> ipv4 = dev->GetNode()->GetObject<Ipv4>();
    int32_t idx = ipv4->GetInterfaceForDevice(dev);
    if (idx < 0)
    {
        idx = ipv4->AddInterface(dev);
    }
    ipv4->AddAddress(idx, Ipv4InterfaceAddress(Ipv4Address(addr), Ipv4Mask(mask)));
    ipv4->SetUp(idx);
}

// Interface index on node 'n' whose subnet contains 'nh' (used to bind static routes).
static uint32_t
IfForNextHop(Ptr<Node> n, Ipv4Address nh)
{
    Ptr<Ipv4> ipv4 = n->GetObject<Ipv4>();
    for (uint32_t i = 0; i < ipv4->GetNInterfaces(); ++i)
    {
        for (uint32_t j = 0; j < ipv4->GetNAddresses(i); ++j)
        {
            Ipv4InterfaceAddress ifa = ipv4->GetAddress(i, j);
            if (ifa.GetLocal().CombineMask(ifa.GetMask()) == nh.CombineMask(ifa.GetMask()))
            {
                return i;
            }
        }
    }
    NS_FATAL_ERROR("No interface on node " << n->GetId() << " reaches next hop " << nh);
}

static Ptr<Ipv4StaticRouting>
StaticRouting(Ptr<Node> n)
{
    return Ipv4RoutingHelper::GetRouting<Ipv4StaticRouting>(
        n->GetObject<Ipv4>()->GetRoutingProtocol());
}

static void
StaticRoute(Ptr<Node> n, const char* net, const char* mask, const char* nextHop)
{
    Ipv4Address nh(nextHop);
    StaticRouting(n)->AddNetworkRouteTo(Ipv4Address(net),
                                        Ipv4Mask(mask),
                                        nh,
                                        IfForNextHop(n, nh));
}

static void
DefaultRoute(Ptr<Node> n, const char* nextHop)
{
    Ipv4Address nh(nextHop);
    StaticRouting(n)->SetDefaultRoute(nh, IfForNextHop(n, nh));
}

// Count forwarded packets per router and direction; data segments are >200 bytes, ACKs are small.
static void
OnForward(std::string ctx, const Ipv4Header& h, Ptr<const Packet> p, uint32_t)
{
    const std::string key = "/NodeList/";
    size_t s = ctx.find(key) + key.size();
    uint32_t id = std::stoul(ctx.substr(s, ctx.find('/', s) - s));
    std::string dir = (h.GetSource() == Ipv4Address("10.22.1.2")) ? "A->B" : "B->A";
    dir += (p->GetSize() > 200) ? " data" : " ack";
    g_fwd[{g_label[id], dir}]++;
}

int
main(int argc, char* argv[])
{
    uint64_t maxMiB = 64;      // 64 MiB (or 48 MiB for the repeat run)
    double recvStart = 1.0;    // receiver (PacketSink) start
    double sendStart = 1.2;    // sender (BulkSend) start
    double stopTime = 45.0;    // simulation stop

    CommandLine cmd(__FILE__);
    cmd.AddValue("maxMiB", "BulkSend MaxBytes in MiB", maxMiB);
    cmd.AddValue("stop", "Simulation stop time (s)", stopTime);
    cmd.Parse(argc, argv);

    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(1448));

    // ----- Nodes -----
    NodeContainer hosts;
    hosts.Create(2);
    Ptr<Node> hostA = hosts.Get(0);
    Ptr<Node> hostB = hosts.Get(1);
    NodeContainer routers;
    routers.Create(6);
    auto R = [&](int i) { return routers.Get(i - 1); };
    NodeContainer switches;
    switches.Create(2);
    for (int i = 1; i <= 6; ++i)
    {
        g_label[R(i)->GetId()] = "R" + std::to_string(i);
    }

    // ----- LANs: CSMA 80 Mbps, 8 us, one bridged switch per LAN -----
    CsmaHelper csma;
    csma.SetChannelAttribute("DataRate", StringValue("80Mbps"));
    csma.SetChannelAttribute("Delay", TimeValue(MicroSeconds(8)));

    auto attach = [&](Ptr<Node> host, Ptr<Node> sw, NetDeviceContainer& ports) {
        NetDeviceContainer d = csma.Install(NodeContainer(host, sw));
        ports.Add(d.Get(1));
        return d.Get(0); // host-side device
    };

    NetDeviceContainer portsA, portsB;
    Ptr<NetDevice> devHostA = attach(hostA, switches.Get(0), portsA);
    Ptr<NetDevice> devR1Lan = attach(R(1), switches.Get(0), portsA);
    BridgeHelper bridge;
    bridge.Install(switches.Get(0), portsA);

    Ptr<NetDevice> devHostB = attach(hostB, switches.Get(1), portsB);
    Ptr<NetDevice> devR6Lan = attach(R(6), switches.Get(1), portsB);
    bridge.Install(switches.Get(1), portsB);

    // ----- Core links: PointToPoint 30 Mbps, 4 ms -----
    PointToPointHelper p2p;
    p2p.SetDeviceAttribute("DataRate", StringValue("30Mbps"));
    p2p.SetChannelAttribute("Delay", StringValue("4ms"));

    struct Core
    {
        int a, b;
        const char* ipA;
        const char* ipB;
        NetDeviceContainer devs;
    };
    // Lower-numbered router gets .1, the other router gets .2 on each /30.
    std::vector<Core> cores = {
        {1, 2, "10.22.12.1", "10.22.12.2", {}},
        {1, 3, "10.22.13.1", "10.22.13.2", {}},
        {2, 3, "10.22.23.1", "10.22.23.2", {}},
        {2, 4, "10.22.24.1", "10.22.24.2", {}},
        {3, 5, "10.22.35.1", "10.22.35.2", {}},
        {4, 5, "10.22.45.1", "10.22.45.2", {}},
        {4, 6, "10.22.46.1", "10.22.46.2", {}},
        {5, 6, "10.22.56.1", "10.22.56.2", {}},
    };
    for (auto& c : cores)
    {
        c.devs = p2p.Install(NodeContainer(R(c.a), R(c.b)));
    }

    // ----- Internet stack (hosts and routers) -----
    InternetStackHelper stack;
    stack.Install(hosts);
    stack.Install(routers);

    // ----- IPv4 addressing -----
    AssignIp(devHostA, "10.22.1.2", "255.255.255.0");
    AssignIp(devR1Lan, "10.22.1.1", "255.255.255.0");
    AssignIp(devHostB, "10.22.6.2", "255.255.255.0");
    AssignIp(devR6Lan, "10.22.6.1", "255.255.255.0");
    for (auto& c : cores)
    {
        AssignIp(c.devs.Get(0), c.ipA, "255.255.255.252");
        AssignIp(c.devs.Get(1), c.ipB, "255.255.255.252");
    }

    // ----- Manual static routes (derived from the assignment's route list) -----
    DefaultRoute(hostA, "10.22.1.1");                   // Host A -> R1
    DefaultRoute(hostB, "10.22.6.1");                   // Host B -> R6

    StaticRoute(R(1), "10.22.6.0", "255.255.255.0", "10.22.13.2"); // R1: LAN B via R3
    StaticRoute(R(2), "10.22.1.0", "255.255.255.0", "10.22.12.1"); // R2: LAN A via R1
    StaticRoute(R(2), "10.22.6.0", "255.255.255.0", "10.22.24.2"); // R2: LAN B via R4
    StaticRoute(R(3), "10.22.1.0", "255.255.255.0", "10.22.13.1"); // R3: LAN A via R1
    StaticRoute(R(3), "10.22.6.0", "255.255.255.0", "10.22.35.2"); // R3: LAN B via R5
    StaticRoute(R(4), "10.22.1.0", "255.255.255.0", "10.22.24.1"); // R4: LAN A via R2
    StaticRoute(R(4), "10.22.6.0", "255.255.255.0", "10.22.46.2"); // R4: LAN B via R6
    StaticRoute(R(5), "10.22.1.0", "255.255.255.0", "10.22.35.1"); // R5: LAN A via R3
    StaticRoute(R(5), "10.22.6.0", "255.255.255.0", "10.22.56.2"); // R5: LAN B via R6
    StaticRoute(R(6), "10.22.1.0", "255.255.255.0", "10.22.46.1"); // R6: LAN A via R4

    // ----- Applications -----
    const uint16_t port = 9;
    PacketSinkHelper sink("ns3::TcpSocketFactory",
                          InetSocketAddress(Ipv4Address::GetAny(), port));
    ApplicationContainer sinkApps = sink.Install(hostB);
    sinkApps.Start(Seconds(recvStart));
    sinkApps.Stop(Seconds(stopTime));

    BulkSendHelper bulk("ns3::TcpSocketFactory",
                        InetSocketAddress(Ipv4Address("10.22.6.2"), port));
    bulk.SetAttribute("MaxBytes", UintegerValue(maxMiB * 1024 * 1024));
    bulk.SetAttribute("SendSize", UintegerValue(1448));
    ApplicationContainer srcApps = bulk.Install(hostA);
    srcApps.Start(Seconds(sendStart));
    srcApps.Stop(Seconds(stopTime));

    // ----- Path evidence: count forwarded packets on every router -----
    Config::Connect("/NodeList/*/$ns3::Ipv4L3Protocol/UnicastForward",
                    MakeCallback(&OnForward));

    // ----- FlowMonitor -----
    FlowMonitorHelper flowHelper;
    Ptr<FlowMonitor> monitor = flowHelper.InstallAll();

    std::cout << "ns-3 version: 3.42 | run: MaxBytes = " << maxMiB << " MiB ("
              << maxMiB * 1024 * 1024 << " bytes), SendSize = 1448 bytes, stop = " << stopTime
              << " s" << std::endl;

    Simulator::Stop(Seconds(stopTime));
    Simulator::Run();

    // ----- Results -----
    Ptr<PacketSink> rx = DynamicCast<PacketSink>(sinkApps.Get(0));
    uint64_t expected = maxMiB * 1024 * 1024;
    std::cout << "\nBytesReceived = " << rx->GetTotalRx() << " (" << maxMiB << " MiB, expected "
              << expected << ")" << std::endl;
    std::cout << (rx->GetTotalRx() == expected ? "TCP transfer COMPLETE: all bytes received"
                                               : "TCP transfer INCOMPLETE")
              << std::endl;

    std::cout << "\nForwarded packets per router (path evidence):" << std::endl;
    for (const auto& kv : g_fwd)
    {
        std::cout << "  " << kv.first.first << "  " << kv.first.second << " : " << kv.second
                  << std::endl;
    }

    monitor->CheckForLostPackets();
    Ptr<Ipv4FlowClassifier> classifier =
        DynamicCast<Ipv4FlowClassifier>(flowHelper.GetClassifier());
    std::cout << "\nFlowMonitor summary:" << std::endl;
    for (const auto& kv : monitor->GetFlowStats())
    {
        Ipv4FlowClassifier::FiveTuple t = classifier->FindFlow(kv.first);
        const FlowMonitor::FlowStats& st = kv.second;
        double duration = (st.timeLastRxPacket - st.timeFirstTxPacket).GetSeconds();
        double thrMbps = duration > 0 ? st.rxBytes * 8.0 / duration / 1e6 : 0.0;
        double avgDelayMs =
            st.rxPackets > 0 ? st.delaySum.GetMilliSeconds() / double(st.rxPackets) : 0.0;
        double lossPct = st.txPackets > 0 ? 100.0 * st.lostPackets / double(st.txPackets) : 0.0;
        std::cout << "  flow " << t.sourceAddress << ":" << t.sourcePort << " -> "
                  << t.destinationAddress << ":" << t.destinationPort << "\n"
                  << "    tx: " << st.txPackets << " pkts / " << st.txBytes << " B,"
                  << "  rx: " << st.rxPackets << " pkts / " << st.rxBytes << " B\n"
                  << "    throughput: " << thrMbps << " Mbps, avg delay: " << avgDelayMs
                  << " ms, lost: " << st.lostPackets << " pkts (" << lossPct << " %)"
                  << std::endl;
    }

    Simulator::Destroy();
    return 0;
}
