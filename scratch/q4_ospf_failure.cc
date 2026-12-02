// Part (c): OSPF-like shortest-path routing (Ipv4GlobalRouting baseline) with a link failure and restore.

//
//  LAN A 10.54.1.0/24 : R1 = 10.54.1.1, Host A = 10.54.1.2   (CSMA 100 Mbps, bridged switch)
//  LAN B 10.54.7.0/24 : R7 = 10.54.7.1, Host B = 10.54.7.2   (CSMA 100 Mbps, bridged switch)
//  Slow path (3 hops, core cost 3*9 = 27): R1-R2-R4-R7   PointToPoint 20 Mbps, 5 ms, metric 9
//  Fast path (4 hops, core cost 4*2 = 8) : R1-R3-R5-R6-R7 PointToPoint 60 Mbps, 5 ms, metric 2
//
// Run (baseline, fast metric 2):  ./ns3 run "scratch/q4_ospf_failure"
// Run (fast metric 8):            ./ns3 run "scratch/q4_ospf_failure --fastMetric=8 --stop=200"

#include "ns3/applications-module.h"
#include "ns3/bridge-module.h"
#include "ns3/core-module.h"
#include "ns3/csma-module.h"
#include "ns3/flow-monitor-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"

#include <map>
#include <tuple>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("Q4OspfFailure");

static std::map<std::tuple<std::string, std::string, int>, uint64_t> g_fwd; // (router, dir, window)

static void
Event(const std::string& msg)
{
    std::cout << "[t=" << Simulator::Now().GetSeconds() << " s] " << msg << std::endl;
}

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

static void
SetMetricOn(Ptr<NetDevice> dev, uint16_t metric)
{
    Ptr<Ipv4> ipv4 = dev->GetNode()->GetObject<Ipv4>();
    ipv4->SetMetric(ipv4->GetInterfaceForDevice(dev), metric);
}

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
    NS_FATAL_ERROR("No interface reaches next hop " << nh);
}

// Hosts only get a default route toward their LAN router (as specified); routers use shortest paths.
static void
DefaultRoute(Ptr<Node> n, const char* nextHop)
{
    Ipv4Address nh(nextHop);
    Ipv4RoutingHelper::GetRouting<Ipv4StaticRouting>(n->GetObject<Ipv4>()->GetRoutingProtocol())
        ->SetDefaultRoute(nh, IfForNextHop(n, nh));
}

struct CoreLink
{
    std::string name;
    NetDeviceContainer devs;
};

// Bring both ends of a core link down/up, then recompute the global routing tables.
static void
SetLinkState(CoreLink* link, bool up)
{
    for (uint32_t k = 0; k < 2; ++k)
    {
        Ptr<Ipv4> ipv4 = link->devs.Get(k)->GetNode()->GetObject<Ipv4>();
        int32_t idx = ipv4->GetInterfaceForDevice(link->devs.Get(k));
        up ? ipv4->SetUp(idx) : ipv4->SetDown(idx);
    }
    Event(std::string(up ? "RESTORE  " : "FAILURE  ") + "interface " + link->name +
          (up ? " up" : " down") + "; recomputing global routing tables");
    Ipv4GlobalRoutingHelper::RecomputeRoutingTables();
}

static void
SinkProgress(Ptr<PacketSink> sink, double period, double stop)
{
    std::cout << "[t=" << Simulator::Now().GetSeconds() << " s] sink progress: "
              << sink->GetTotalRx() << " bytes received" << std::endl;
    if (Simulator::Now().GetSeconds() + period <= stop)
    {
        Simulator::Schedule(Seconds(period), &SinkProgress, sink, period, stop);
    }
}

static void
OnForward(std::string ctx, const Ipv4Header& h, Ptr<const Packet> p, uint32_t)
{
    static const std::string key = "/NodeList/";
    size_t s = ctx.find(key) + key.size();
    uint32_t id = std::stoul(ctx.substr(s, ctx.find('/', s) - s));
    std::string router = "node" + std::to_string(id);
    std::string dir = (h.GetSource() == Ipv4Address("10.54.1.2")) ? "A->B" : "B->A";
    dir += (p->GetSize() > 200) ? " data" : " ack";
    int window = static_cast<int>(Simulator::Now().GetSeconds()) / 5 * 5;
    g_fwd[{router, dir, window}]++;
}

int
main(int argc, char* argv[])
{
    uint64_t maxMiB = 300;
    uint16_t fastMetric = 2;   // 2 (baseline) or 8 (repeat run)
    uint16_t slowMetric = 9;
    double recvStart = 1.0;
    double sendStart = 1.2;
    double failAt = 18.0;
    double restoreAt = 43.0;
    double stopTime = 115.0;
    double progressPeriod = 2.0;

    CommandLine cmd(__FILE__);
    cmd.AddValue("maxMiB", "BulkSend MaxBytes in MiB", maxMiB);
    cmd.AddValue("fastMetric", "Metric on all fast-core interfaces", fastMetric);
    cmd.AddValue("slowMetric", "Metric on all slow-core interfaces", slowMetric);
    cmd.AddValue("fail", "Time to fail R3-R5", failAt);
    cmd.AddValue("restore", "Time to restore R3-R5", restoreAt);
    cmd.AddValue("stop", "Simulation stop time", stopTime);
    cmd.Parse(argc, argv);

    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(1448));

    // ----- Nodes -----
    NodeContainer hosts;
    hosts.Create(2);
    Ptr<Node> hostA = hosts.Get(0), hostB = hosts.Get(1);
    NodeContainer routers;
    routers.Create(7);
    auto R = [&](int i) { return routers.Get(i - 1); };
    NodeContainer switches;
    switches.Create(2);

    // ----- LANs -----
    CsmaHelper csma;
    csma.SetChannelAttribute("DataRate", StringValue("100Mbps"));
    csma.SetChannelAttribute("Delay", TimeValue(MicroSeconds(8)));
    auto attach = [&](Ptr<Node> host, Ptr<Node> sw, NetDeviceContainer& ports) {
        NetDeviceContainer d = csma.Install(NodeContainer(host, sw));
        ports.Add(d.Get(1));
        return d.Get(0);
    };
    BridgeHelper bridge;
    NetDeviceContainer portsA, portsB;
    Ptr<NetDevice> devHostA = attach(hostA, switches.Get(0), portsA);
    Ptr<NetDevice> devR1Lan = attach(R(1), switches.Get(0), portsA);
    bridge.Install(switches.Get(0), portsA);
    Ptr<NetDevice> devHostB = attach(hostB, switches.Get(1), portsB);
    Ptr<NetDevice> devR7Lan = attach(R(7), switches.Get(1), portsB);
    bridge.Install(switches.Get(1), portsB);

    // ----- Core links -----
    struct Spec
    {
        int a, b;
        const char* ipA;
        const char* ipB;
        const char* name;
        bool fast;
    };
    std::vector<Spec> specs = {
        {1, 2, "10.54.12.1", "10.54.12.2", "R1-R2", false},
        {2, 4, "10.54.24.1", "10.54.24.2", "R2-R4", false},
        {4, 7, "10.54.47.1", "10.54.47.2", "R4-R7", false},
        {1, 3, "10.54.13.1", "10.54.13.2", "R1-R3", true},
        {3, 5, "10.54.35.1", "10.54.35.2", "R3-R5", true},
        {5, 6, "10.54.56.1", "10.54.56.2", "R5-R6", true},
        {6, 7, "10.54.67.1", "10.54.67.2", "R6-R7", true},
    };
    PointToPointHelper slowP2p, fastP2p;
    slowP2p.SetDeviceAttribute("DataRate", StringValue("20Mbps"));
    slowP2p.SetChannelAttribute("Delay", StringValue("5ms"));
    fastP2p.SetDeviceAttribute("DataRate", StringValue("60Mbps"));
    fastP2p.SetChannelAttribute("Delay", StringValue("5ms"));

    std::vector<CoreLink> cores;
    for (const auto& s : specs)
    {
        CoreLink link;
        link.name = s.name;
        link.devs = (s.fast ? fastP2p : slowP2p).Install(NodeContainer(R(s.a), R(s.b)));
        cores.push_back(link);
    }

    // ----- Stacks -----
    InternetStackHelper stack;
    stack.Install(hosts);
    stack.Install(routers);

    // ----- Addresses -----
    AssignIp(devHostA, "10.54.1.2", "255.255.255.0");
    AssignIp(devR1Lan, "10.54.1.1", "255.255.255.0");
    AssignIp(devHostB, "10.54.7.2", "255.255.255.0");
    AssignIp(devR7Lan, "10.54.7.1", "255.255.255.0");
    for (size_t i = 0; i < specs.size(); ++i)
    {
        AssignIp(cores[i].devs.Get(0), specs[i].ipA, "255.255.255.252");
        AssignIp(cores[i].devs.Get(1), specs[i].ipB, "255.255.255.252");
        uint16_t m = specs[i].fast ? fastMetric : slowMetric;
        SetMetricOn(cores[i].devs.Get(0), m); // both ends carry the link metric
        SetMetricOn(cores[i].devs.Get(1), m);
    }

    // Host default routes (as specified).
    DefaultRoute(hostA, "10.54.1.1");
    DefaultRoute(hostB, "10.54.7.1");

    // Shortest-path routes from the interface metrics (no manual static routes for routers).
    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    // Path costs for the two metric configurations (sum of core-link metrics along each path).
    std::cout << "Path costs (core links): slow R1-R2-R4-R7 = 3 x " << slowMetric << " = "
              << 3 * slowMetric << ", fast R1-R3-R5-R6-R7 = 4 x " << fastMetric << " = "
              << 4 * fastMetric << " => preferred: "
              << ((4 * fastMetric < 3 * slowMetric) ? "FAST" : "SLOW") << " path" << std::endl;

    // ----- Link failure and recovery on the preferred (fast) path -----
    CoreLink* r3r5 = &cores[4];
    Simulator::Schedule(Seconds(failAt), &SetLinkState, r3r5, false);
    Simulator::Schedule(Seconds(restoreAt), &SetLinkState, r3r5, true);

    // ----- Applications -----
    const uint16_t port = 9;
    PacketSinkHelper sink("ns3::TcpSocketFactory",
                          InetSocketAddress(Ipv4Address::GetAny(), port));
    ApplicationContainer sinkApps = sink.Install(hostB);
    sinkApps.Start(Seconds(recvStart));
    sinkApps.Stop(Seconds(stopTime));

    BulkSendHelper bulk("ns3::TcpSocketFactory",
                        InetSocketAddress(Ipv4Address("10.54.7.2"), port));
    bulk.SetAttribute("MaxBytes", UintegerValue(maxMiB * 1024 * 1024));
    bulk.SetAttribute("SendSize", UintegerValue(1448));
    ApplicationContainer srcApps = bulk.Install(hostA);
    srcApps.Start(Seconds(sendStart));
    srcApps.Stop(Seconds(stopTime));

    Ptr<PacketSink> rx = DynamicCast<PacketSink>(sinkApps.Get(0));
    Simulator::Schedule(Seconds(progressPeriod), &SinkProgress, rx, progressPeriod, stopTime);

    // ----- Routing-table snapshots -----
    AsciiTraceHelper ascii;
    Ptr<OutputStreamWrapper> rtStream =
        ascii.CreateFileStream("q4-routing-tables-fast" + std::to_string(fastMetric) + ".txt");
    for (double t : {14.0, 25.0, 55.0})
    {
        Ipv4RoutingHelper::PrintRoutingTableAllAt(Seconds(t), rtStream);
    }

    Config::Connect("/NodeList/*/$ns3::Ipv4L3Protocol/UnicastForward",
                    MakeCallback(&OnForward));

    FlowMonitorHelper flowHelper;
    Ptr<FlowMonitor> monitor = flowHelper.InstallAll();

    std::cout << "ns-3 version: 3.42 | Ipv4GlobalRouting (OSPF-like baseline) | fastMetric="
              << fastMetric << " | MaxBytes=" << maxMiB << " MiB | fail R3-R5 " << failAt
              << " s, restore " << restoreAt << " s | stop " << stopTime << " s" << std::endl;

    Simulator::Stop(Seconds(stopTime));
    Simulator::Run();

    // ----- Results -----
    uint64_t expected = maxMiB * 1024 * 1024;
    std::cout << "\nfinal BytesReceived = " << rx->GetTotalRx() << " (expected " << expected
              << ")" << std::endl;
    std::cout << (rx->GetTotalRx() == expected ? "Full file received before stop time"
                                               : "File NOT fully received before stop time")
              << std::endl;

    std::cout << "\nData/ACK forwarding per router, 5 s windows (preferred vs fallback path):"
              << std::endl;
    for (const auto& kv : g_fwd)
    {
        std::cout << "  t=[" << std::get<2>(kv.first) << "," << std::get<2>(kv.first) + 5 << ") "
                  << std::get<0>(kv.first) << "  " << std::get<1>(kv.first) << " : "
                  << kv.second << std::endl;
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
        std::cout << "  flow " << t.sourceAddress << " -> " << t.destinationAddress
                  << "  tx " << st.txPackets << " pkts / " << st.txBytes << " B,  rx "
                  << st.rxPackets << " pkts / " << st.rxBytes << " B\n"
                  << "    throughput " << thrMbps << " Mbps, avg delay " << avgDelayMs
                  << " ms, lost " << st.lostPackets << " pkts (" << lossPct << " %)"
                  << std::endl;
    }

    Simulator::Destroy();
    return 0;
}
