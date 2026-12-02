// Part (b): OLSR dynamic routing with two link failures and recoveries.
//
//  LAN A 10.33.1.0/24 : R1 = 10.33.1.1, Host A = 10.33.1.2  (CSMA 100 Mbps, 8 us, bridged switch)
//  LAN B 10.33.4.0/24 : R4 = 10.33.4.1, Host B = 10.33.4.2  (CSMA 100 Mbps, 8 us, bridged switch)
//  Core links: PointToPoint 20 Mbps, 5 ms
//    R1-R2 10.33.12.0/30, R2-R4 10.33.24.0/30   -> Path 1 (2 hops): R1 R2 R4
//    R1-R3 10.33.13.0/30, R3-R5 10.33.35.0/30, R4-R5 10.33.45.0/30 -> Path 2 (3 hops): R1 R3 R5 R4
//
// Routers run OLSR (no manual route computation). Hosts only have a default route to their LAN router.
// Failures use a two-way packet-drop model (ReceiveErrorModel on both ends of the link).
//
// Run (baseline):          ./ns3 run "scratch/part3_olsr"
// Run (first failure 24s): ./ns3 run "scratch/part3_olsr --fail1=24"

#include "ns3/applications-module.h"
#include "ns3/bridge-module.h"
#include "ns3/core-module.h"
#include "ns3/csma-module.h"
#include "ns3/flow-monitor-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/olsr-helper.h"
#include "ns3/olsr-routing-protocol.h"
#include "ns3/point-to-point-module.h"

#include <map>
#include <tuple>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("Part3Olsr");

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

// Hosts only get a default route toward their LAN router (as specified); routers use OLSR.
static void
DefaultRoute(Ptr<Node> n, const char* nextHop)
{
    Ipv4Address nh(nextHop);
    Ipv4RoutingHelper::GetRouting<Ipv4StaticRouting>(n->GetObject<Ipv4>()->GetRoutingProtocol())
        ->SetDefaultRoute(nh, IfForNextHop(n, nh));
}

static Ptr<RateErrorModel>
MakeDropModel()
{
    Ptr<RateErrorModel> em = CreateObject<RateErrorModel>();
    em->SetAttribute("ErrorRate", DoubleValue(1.0)); // every packet received is dropped
    em->SetAttribute("ErrorUnit", EnumValue(RateErrorModel::ERROR_UNIT_PACKET));
    em->Disable();                                   // link healthy until the failure time
    return em;
}

struct CoreLink
{
    std::string name;
    NetDeviceContainer devs;
    std::vector<Ptr<RateErrorModel>> drops; // one model per end => two-way drop
};

static void
SetLinkDrop(CoreLink* link, bool failed)
{
    for (auto& m : link->drops)
    {
        failed ? m->Enable() : m->Disable();
    }
    Event(std::string(failed ? "FAILURE  " : "RESTORE  ") + "link " + link->name +
          (failed ? " down (two-way packet drop)" : " up (packets delivered again)"));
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

// Count forwarded data (>200 B) and ACK packets per router per 5-second window.
static void
OnForward(std::string ctx, const Ipv4Header& h, Ptr<const Packet> p, uint32_t)
{
    static const std::string key = "/NodeList/";
    size_t s = ctx.find(key) + key.size();
    uint32_t id = std::stoul(ctx.substr(s, ctx.find('/', s) - s));
    std::string router = "node" + std::to_string(id);
    std::string dir = (h.GetSource() == Ipv4Address("10.33.1.2")) ? "A->B" : "B->A";
    dir += (p->GetSize() > 200) ? " data" : " ack";
    int window = static_cast<int>(Simulator::Now().GetSeconds()) / 5 * 5;
    g_fwd[{router, dir, window}]++;
}

int
main(int argc, char* argv[])
{
    uint64_t maxMiB = 180;     // 180 MiB file
    double recvStart = 1.0;
    double sendStart = 1.2;
    double fail1 = 20.0, restore1 = 32.0; // R2 <-> R4
    double fail2 = 50.0, restore2 = 62.0; // R1 <-> R2
    double stopTime = 140.0;
    double progressPeriod = 2.0;

    CommandLine cmd(__FILE__);
    cmd.AddValue("maxMiB", "BulkSend MaxBytes in MiB", maxMiB);
    cmd.AddValue("fail1", "Time to fail link R2-R4", fail1);
    cmd.AddValue("restore1", "Time to restore link R2-R4", restore1);
    cmd.AddValue("fail2", "Time to fail link R1-R2", fail2);
    cmd.AddValue("restore2", "Time to restore link R1-R2", restore2);
    cmd.AddValue("stop", "Simulation stop time", stopTime);
    cmd.Parse(argc, argv);

    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(1448));

    // ----- Nodes -----
    NodeContainer hosts;
    hosts.Create(2);
    Ptr<Node> hostA = hosts.Get(0), hostB = hosts.Get(1);
    NodeContainer routers;
    routers.Create(5);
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
    Ptr<NetDevice> devR4Lan = attach(R(4), switches.Get(1), portsB);
    bridge.Install(switches.Get(1), portsB);

    // ----- Core links: PointToPoint 20 Mbps, 5 ms -----
    PointToPointHelper p2p;
    p2p.SetDeviceAttribute("DataRate", StringValue("20Mbps"));
    p2p.SetChannelAttribute("Delay", StringValue("5ms"));

    struct Spec
    {
        int a, b;
        const char* ipA;
        const char* ipB;
        const char* name;
    };
    // Lower-numbered router gets .1, the other router gets .2 on each /30.
    std::vector<Spec> specs = {
        {1, 2, "10.33.12.1", "10.33.12.2", "R1-R2"},
        {2, 4, "10.33.24.1", "10.33.24.2", "R2-R4"},
        {1, 3, "10.33.13.1", "10.33.13.2", "R1-R3"},
        {3, 5, "10.33.35.1", "10.33.35.2", "R3-R5"},
        {4, 5, "10.33.45.1", "10.33.45.2", "R4-R5"},
    };
    std::vector<CoreLink> cores;
    for (const auto& s : specs)
    {
        CoreLink link;
        link.name = s.name;
        link.devs = p2p.Install(NodeContainer(R(s.a), R(s.b)));
        cores.push_back(link);
    }

    // ----- Stacks: routers with OLSR, hosts with the default stack -----
    OlsrHelper olsr;
    Ipv4ListRoutingHelper list;
    Ipv4StaticRoutingHelper staticRouting; // connected routes live here; needed alongside OLSR
    list.Add(staticRouting, 0);
    list.Add(olsr, 10);
    InternetStackHelper routerStack;
    routerStack.SetRoutingHelper(list);
    routerStack.Install(routers);
    InternetStackHelper hostStack;
    hostStack.Install(hosts);

    // ----- Addresses -----
    AssignIp(devHostA, "10.33.1.2", "255.255.255.0");
    AssignIp(devR1Lan, "10.33.1.1", "255.255.255.0");
    AssignIp(devHostB, "10.33.4.2", "255.255.255.0");
    AssignIp(devR4Lan, "10.33.4.1", "255.255.255.0");
    for (size_t i = 0; i < specs.size(); ++i)
    {
        AssignIp(cores[i].devs.Get(0), specs[i].ipA, "255.255.255.252");
        AssignIp(cores[i].devs.Get(1), specs[i].ipB, "255.255.255.252");
    }

    // Host default routes (as specified).
    DefaultRoute(hostA, "10.33.1.1");
    DefaultRoute(hostB, "10.33.4.1");

    // OLSR host-network announcements so routers can reach the LANs' hosts (OLSR option, not a route).
    Ipv4RoutingHelper::GetRouting<olsr::RoutingProtocol>(
        R(1)->GetObject<Ipv4>()->GetRoutingProtocol())
        ->AddHostNetworkAssociation(Ipv4Address("10.33.1.0"), Ipv4Mask("255.255.255.0"));
    Ipv4RoutingHelper::GetRouting<olsr::RoutingProtocol>(
        R(4)->GetObject<Ipv4>()->GetRoutingProtocol())
        ->AddHostNetworkAssociation(Ipv4Address("10.33.4.0"), Ipv4Mask("255.255.255.0"));

    // ----- Two-way packet-drop failure model on the failing links -----
    // (index 1 = R2-R4, index 0 = R1-R2 in 'cores'); both ends of each link drop packets.
    CoreLink& r1r2 = cores[0];
    CoreLink& r2r4 = cores[1];
    for (CoreLink* link : {&r1r2, &r2r4})
    {
        for (uint32_t k = 0; k < 2; ++k)
        {
            Ptr<RateErrorModel> em = MakeDropModel();
            link->devs.Get(k)->SetAttribute("ReceiveErrorModel", PointerValue(em));
            link->drops.push_back(em);
        }
    }
    Simulator::Schedule(Seconds(fail1), &SetLinkDrop, &r2r4, true);
    Simulator::Schedule(Seconds(restore1), &SetLinkDrop, &r2r4, false);
    Simulator::Schedule(Seconds(fail2), &SetLinkDrop, &r1r2, true);
    Simulator::Schedule(Seconds(restore2), &SetLinkDrop, &r1r2, false);

    // ----- Applications -----
    const uint16_t port = 9;
    PacketSinkHelper sink("ns3::TcpSocketFactory",
                          InetSocketAddress(Ipv4Address::GetAny(), port));
    ApplicationContainer sinkApps = sink.Install(hostB);
    sinkApps.Start(Seconds(recvStart));
    sinkApps.Stop(Seconds(stopTime));

    BulkSendHelper bulk("ns3::TcpSocketFactory",
                        InetSocketAddress(Ipv4Address("10.33.4.2"), port));
    bulk.SetAttribute("MaxBytes", UintegerValue(maxMiB * 1024 * 1024));
    bulk.SetAttribute("SendSize", UintegerValue(1448));
    ApplicationContainer srcApps = bulk.Install(hostA);
    srcApps.Start(Seconds(sendStart));
    srcApps.Stop(Seconds(stopTime));

    Ptr<PacketSink> rx = DynamicCast<PacketSink>(sinkApps.Get(0));
    Simulator::Schedule(Seconds(progressPeriod), &SinkProgress, rx, progressPeriod, stopTime);

    // ----- OLSR routing-table snapshots -----
    AsciiTraceHelper ascii;
    Ptr<OutputStreamWrapper> rtStream = ascii.CreateFileStream("part3-olsr-routing-tables.txt");
    for (double t : {16.0, 28.0, 40.0, 58.0, 74.0})
    {
        Ipv4RoutingHelper::PrintRoutingTableAllAt(Seconds(t), rtStream);
        Simulator::Schedule(Seconds(t), [t]() {
            std::cout << "[t=" << t << " s] OLSR routing tables written to "
                         "part3-olsr-routing-tables.txt"
                      << std::endl;
        });
    }

    Config::Connect("/NodeList/*/$ns3::Ipv4L3Protocol/UnicastForward",
                    MakeCallback(&OnForward));

    FlowMonitorHelper flowHelper;
    Ptr<FlowMonitor> monitor = flowHelper.InstallAll();

    std::cout << "ns-3 version: 3.42 | OLSR | MaxBytes=" << maxMiB << " MiB | failures: R2-R4 "
              << fail1 << "-" << restore1 << " s, R1-R2 " << fail2 << "-" << restore2 << " s"
              << std::endl;

    Simulator::Stop(Seconds(stopTime));
    Simulator::Run();

    // ----- Results -----
    uint64_t expected = maxMiB * 1024 * 1024;
    std::cout << "\nfinal BytesReceived = " << rx->GetTotalRx() << " (expected " << expected
              << ")" << std::endl;
    std::cout << (rx->GetTotalRx() == expected ? "Full file received before stop time"
                                               : "File NOT fully received before stop time")
              << std::endl;

    std::cout << "\nData/ACK forwarding per router, 5 s windows (path evidence):" << std::endl;
    for (const auto& kv : g_fwd)
    {
        std::cout << "  t=[" << std::get<2>(kv.first) << "," << std::get<2>(kv.first) + 5
                  << ") " << std::get<0>(kv.first) << "  " << std::get<1>(kv.first) << " : "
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
        std::cout << "  flow " << t.sourceAddress << " -> " << t.destinationAddress
                  << "  tx " << st.txPackets << " pkts / " << st.txBytes << " B,  rx "
                  << st.rxPackets << " pkts / " << st.rxBytes << " B\n"
                  << "    throughput " << thrMbps << " Mbps, avg delay " << avgDelayMs
                  << " ms, lost " << st.lostPackets << " pkts" << std::endl;
    }

    Simulator::Destroy();
    return 0;
}
