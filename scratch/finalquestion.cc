// Part (d): ARP and IP fragmentation trace audit with UDP echo traffic.
//
//  Host A (10.66.1.2) --- Switch A --- R1 (10.66.1.1, LAN A side) --- R2 --- R3 (10.66.3.1, LAN B side) --- Switch B --- Host B (10.66.3.2)
//  LAN A 10.66.1.0/24, LAN B 10.66.3.0/24 : CSMA 100 Mbps, MTU 4000
//  Core 1 10.66.12.0/30 (R1=.1, R2=.2)    : PointToPoint 50 Mbps, MTU 1400
//  Core 2 10.66.23.0/30 (R2=.1, R3=.2)    : PointToPoint 50 Mbps, MTU 900
//  Routes: Host A default -> R1; R1 -> LAN B via R2; R2 -> LAN A via R1, LAN B via R3; R3 -> LAN A via R2; Host B default -> R3
//
// Run (3000-byte datagrams):  ./ns3 run "scratch/finalquestion --packetSize=3000"
// Run (600-byte datagrams):   ./ns3 run "scratch/finalquestion --packetSize=600"

#include "ns3/applications-module.h"
#include "ns3/bridge-module.h"
#include "ns3/core-module.h"
#include "ns3/csma-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("FinalQuestion");

static uint64_t g_serverRxBytes = 0; // payload bytes that reached Host B's UDP echo server
static uint64_t g_serverRxCount = 0;
static uint64_t g_clientEchoBytes = 0; // echoed bytes that returned to Host A
static uint64_t g_clientEchoCount = 0;

static void
OnServerRx(Ptr<const Packet> p)
{
    g_serverRxBytes += p->GetSize();
    g_serverRxCount++;
}

static void
OnClientRx(Ptr<const Packet> p)
{
    g_clientEchoBytes += p->GetSize();
    g_clientEchoCount++;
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
    StaticRouting(n)->AddNetworkRouteTo(Ipv4Address(net), Ipv4Mask(mask), nh, IfForNextHop(n, nh));
}

static void
DefaultRoute(Ptr<Node> n, const char* nextHop)
{
    Ipv4Address nh(nextHop);
    StaticRouting(n)->SetDefaultRoute(nh, IfForNextHop(n, nh));
}

int
main(int argc, char* argv[])
{
    uint32_t packetSize = 3000; // UDP payload bytes (also run with 600)
    uint32_t maxPackets = 5;
    double interval = 1.0;
    double recvStart = 1.0;     // echo server start
    double sendStart = 2.0;     // echo client start
    double stopTime = 12.0;
    std::string prefix = "finalq";
    uint32_t arpQueue = 10;     // ARP pending-queue size (ns-3 default is 3; see README)

    CommandLine cmd(__FILE__);
    cmd.AddValue("packetSize", "UDP PacketSize in bytes", packetSize);
    cmd.AddValue("maxPackets", "UDP MaxPackets", maxPackets);
    cmd.AddValue("prefix", "Trace file prefix", prefix);
    cmd.AddValue("arpQueue", "ARP pending-queue size (ns-3 default 3 drops fragments)", arpQueue);
    cmd.Parse(argc, argv);

    // Packets waiting for an ARP reply are held in the ArpCache pending queue.
    // The ns-3 default of 3 is smaller than the 5 fragments that reach R3 at once, so fragments of
    // the first datagram are dropped while ARP for Host B is resolved.
    Config::SetDefault("ns3::ArpCache::PendingQueueSize", UintegerValue(arpQueue));

    LogComponentEnable("UdpEchoClientApplication", LOG_LEVEL_INFO);
    LogComponentEnable("UdpEchoServerApplication", LOG_LEVEL_INFO);

    // ----- Nodes -----
    NodeContainer hosts;
    hosts.Create(2);
    Ptr<Node> hostA = hosts.Get(0), hostB = hosts.Get(1);
    NodeContainer routers;
    routers.Create(3);
    auto R = [&](int i) { return routers.Get(i - 1); };
    NodeContainer switches;
    switches.Create(2);

    // ----- LANs: CSMA 100 Mbps, MTU 4000 on every LAN device (hosts, router ports, switch ports) -----
    CsmaHelper csmaA, csmaB;
    for (CsmaHelper* c : {&csmaA, &csmaB})
    {
        c->SetChannelAttribute("DataRate", StringValue("100Mbps"));
        c->SetChannelAttribute("Delay", TimeValue(MicroSeconds(8)));
        c->SetDeviceAttribute("Mtu", UintegerValue(4000));
    }
    auto attach = [](CsmaHelper& c, Ptr<Node> host, Ptr<Node> sw, NetDeviceContainer& ports) {
        NetDeviceContainer d = c.Install(NodeContainer(host, sw));
        ports.Add(d.Get(1));
        return d.Get(0);
    };
    BridgeHelper bridge;
    NetDeviceContainer portsA, portsB;
    Ptr<NetDevice> devHostA = attach(csmaA, hostA, switches.Get(0), portsA);
    Ptr<NetDevice> devR1Lan = attach(csmaA, R(1), switches.Get(0), portsA);
    NetDeviceContainer brA = bridge.Install(switches.Get(0), portsA);
    brA.Get(0)->SetMtu(4000);

    Ptr<NetDevice> devHostB = attach(csmaB, hostB, switches.Get(1), portsB);
    Ptr<NetDevice> devR3Lan = attach(csmaB, R(3), switches.Get(1), portsB);
    NetDeviceContainer brB = bridge.Install(switches.Get(1), portsB);
    brB.Get(0)->SetMtu(4000);

    // ----- Core links -----
    PointToPointHelper core1, core2;
    core1.SetDeviceAttribute("DataRate", StringValue("50Mbps"));
    core1.SetDeviceAttribute("Mtu", UintegerValue(1400));
    core1.SetChannelAttribute("Delay", StringValue("1ms"));
    core2.SetDeviceAttribute("DataRate", StringValue("50Mbps"));
    core2.SetDeviceAttribute("Mtu", UintegerValue(900));
    core2.SetChannelAttribute("Delay", StringValue("1ms"));
    NetDeviceContainer c1 = core1.Install(NodeContainer(R(1), R(2)));
    NetDeviceContainer c2 = core2.Install(NodeContainer(R(2), R(3)));

    // ----- Internet stack -----
    InternetStackHelper stack;
    stack.Install(hosts);
    stack.Install(routers);

    // ----- Addresses -----
    AssignIp(devHostA, "10.66.1.2", "255.255.255.0");
    AssignIp(devR1Lan, "10.66.1.1", "255.255.255.0");
    AssignIp(devHostB, "10.66.3.2", "255.255.255.0");
    AssignIp(devR3Lan, "10.66.3.1", "255.255.255.0");
    AssignIp(c1.Get(0), "10.66.12.1", "255.255.255.252");
    AssignIp(c1.Get(1), "10.66.12.2", "255.255.255.252");
    AssignIp(c2.Get(0), "10.66.23.1", "255.255.255.252");
    AssignIp(c2.Get(1), "10.66.23.2", "255.255.255.252");

    // ----- Manual static routing -----
    DefaultRoute(hostA, "10.66.1.1");
    StaticRoute(R(1), "10.66.3.0", "255.255.255.0", "10.66.12.2");
    StaticRoute(R(2), "10.66.1.0", "255.255.255.0", "10.66.12.1");
    StaticRoute(R(2), "10.66.3.0", "255.255.255.0", "10.66.23.2");
    StaticRoute(R(3), "10.66.1.0", "255.255.255.0", "10.66.23.1");
    DefaultRoute(hostB, "10.66.3.1");

    // ----- Applications: UDP echo -----
    UdpEchoServerHelper echoServer(9);
    ApplicationContainer serverApps = echoServer.Install(hostB);
    serverApps.Start(Seconds(recvStart));
    serverApps.Stop(Seconds(stopTime));
    serverApps.Get(0)->TraceConnectWithoutContext("Rx", MakeCallback(&OnServerRx));

    UdpEchoClientHelper echoClient(Ipv4Address("10.66.3.2"), 9);
    echoClient.SetAttribute("MaxPackets", UintegerValue(maxPackets));
    echoClient.SetAttribute("Interval", TimeValue(Seconds(interval)));
    echoClient.SetAttribute("PacketSize", UintegerValue(packetSize));
    ApplicationContainer clientApps = echoClient.Install(hostA);
    clientApps.Start(Seconds(sendStart));
    clientApps.Stop(Seconds(stopTime));
    clientApps.Get(0)->TraceConnectWithoutContext("Rx", MakeCallback(&OnClientRx));

    // ----- Routing-table snapshot (before traffic, and during the run) -----
    AsciiTraceHelper ascii;
    Ptr<OutputStreamWrapper> rtStream =
        ascii.CreateFileStream(prefix + "-routing-tables-" + std::to_string(packetSize) + ".txt");
    Ipv4RoutingHelper::PrintRoutingTableAllAt(Seconds(1.5), rtStream);
    Ipv4RoutingHelper::PrintRoutingTableAllAt(Seconds(2.5), rtStream);

    // ----- Traces: ASCII + PCAP on both LANs and both core links -----
    std::string tag = "-" + std::to_string(packetSize) + "B";
    csmaA.EnableAsciiAll(ascii.CreateFileStream(prefix + "-lanA" + tag + ".tr"));
    csmaA.EnablePcapAll(prefix + "-lanA" + tag);
    csmaB.EnableAsciiAll(ascii.CreateFileStream(prefix + "-lanB" + tag + ".tr"));
    csmaB.EnablePcapAll(prefix + "-lanB" + tag);
    core1.EnableAsciiAll(ascii.CreateFileStream(prefix + "-core1" + tag + ".tr"));
    core1.EnablePcapAll(prefix + "-core1" + tag);
    core2.EnableAsciiAll(ascii.CreateFileStream(prefix + "-core2" + tag + ".tr"));
    core2.EnablePcapAll(prefix + "-core2" + tag);

    std::cout << "ns-3 version: 3.42 | UDP echo PacketSize=" << packetSize << " B, MaxPackets="
              << maxPackets << ", Interval=" << interval << " s, MTUs: LAN 4000 / Core1 1400 / Core2 900"
              << std::endl;

    Simulator::Stop(Seconds(stopTime));
    Simulator::Run();

    // ----- Results -----
    uint64_t sentBytes = uint64_t(packetSize) * maxPackets;
    std::cout << "\nHost A sent " << maxPackets << " datagrams x " << packetSize << " B = "
              << sentBytes << " B of payload" << std::endl;
    std::cout << "Host B received " << g_serverRxCount << " datagrams, " << g_serverRxBytes
              << " B of payload (" << (g_serverRxBytes == sentBytes ? "complete" : "INCOMPLETE")
              << ")" << std::endl;
    std::cout << "Host A received " << g_clientEchoCount << " echo replies, " << g_clientEchoBytes
              << " B (" << (g_clientEchoBytes == sentBytes ? "complete" : "INCOMPLETE") << ")"
              << std::endl;
    std::cout << "Generated traces: " << prefix << "-lanA" << tag << "-*.pcap/.tr, " << prefix
              << "-lanB" << tag << "-*.pcap/.tr, " << prefix << "-core1" << tag << "-*.pcap/.tr, "
              << prefix << "-core2" << tag << "-*.pcap/.tr, " << prefix
              << "-routing-tables-" << packetSize << ".txt" << std::endl;

    Simulator::Destroy();
    return 0;
}
