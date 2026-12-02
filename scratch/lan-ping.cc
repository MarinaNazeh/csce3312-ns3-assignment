// Starting point: ICMP ping across a CSMA LAN built from two hosts and a bridged switch.
//   n0 (10.44.7.10) -- Switch S -- n1 (10.44.7.20), subnet 10.44.7.0/24, CSMA 80 Mbps / 8 us
//
// Run:  ./ns3 run "scratch/lan-ping --stop=11 --payload=72"
//       ./ns3 run "scratch/lan-ping --stop=11 --payload=96"

#include "ns3/applications-module.h"
#include "ns3/bridge-module.h"
#include "ns3/core-module.h"
#include "ns3/csma-module.h"
#include "ns3/internet-apps-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("LanPing");

// Assign an explicit address to the interface that owns 'dev'.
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

int
main(int argc, char* argv[])
{
    double stopTime = 11.0;   // configurable simulation stop time
    uint32_t payload = 72;    // ICMP payload bytes (72 by default, 96 for the re-run)
    bool enablePcap = true;

    CommandLine cmd(__FILE__);
    cmd.AddValue("stop", "Simulation stop time in seconds", stopTime);
    cmd.AddValue("payload", "Ping payload size in bytes", payload);
    cmd.AddValue("pcap", "Write PCAP traces of the LAN", enablePcap);
    cmd.Parse(argc, argv);

    // Nodes: two end hosts and a separate switch node.
    NodeContainer hosts;
    hosts.Create(2);
    Ptr<Node> n0 = hosts.Get(0);
    Ptr<Node> n1 = hosts.Get(1);
    NodeContainer sw;
    sw.Create(1);

    // CSMA segments: one point-to-point CSMA channel per host, each terminating on the switch.
    CsmaHelper csma;
    csma.SetChannelAttribute("DataRate", StringValue("80Mbps"));
    csma.SetChannelAttribute("Delay", TimeValue(MicroSeconds(8)));

    NetDeviceContainer hostDevs;
    NetDeviceContainer swPorts;
    for (uint32_t i = 0; i < 2; ++i)
    {
        NetDeviceContainer d = csma.Install(NodeContainer(hosts.Get(i), sw.Get(0)));
        hostDevs.Add(d.Get(0));
        swPorts.Add(d.Get(1));
    }

    // Ethernet switch = bridge over the switch-side ports.
    BridgeHelper bridge;
    bridge.Install(sw.Get(0), swPorts);

    // Internet stack on the end hosts only.
    InternetStackHelper stack;
    stack.Install(hosts);

    AssignIp(hostDevs.Get(0), "10.44.7.10", "255.255.255.0");
    AssignIp(hostDevs.Get(1), "10.44.7.20", "255.255.255.0");

    // Ping from n0 to n1 (PingHelper(remote, local)).
    PingHelper ping(Ipv4Address("10.44.7.20"), Ipv4Address("10.44.7.10"));
    ping.SetAttribute("Interval", TimeValue(Seconds(0.8)));
    ping.SetAttribute("Size", UintegerValue(payload));
    ping.SetAttribute("Count", UintegerValue(0)); // unlimited until simulation stop
    ping.SetAttribute("VerboseMode", EnumValue(Ping::VERBOSE));
    ApplicationContainer apps = ping.Install(n0);
    apps.Start(Seconds(1.0));
    apps.Stop(Seconds(stopTime));

    // Ping application log component (per-packet send/receive events).
    LogComponentEnable("Ping", LOG_LEVEL_INFO);

    if (enablePcap)
    {
        csma.EnablePcapAll("lan-ping");
    }

    std::cout << "ns-3 version: 3.42, payload=" << payload
              << " bytes, stop=" << stopTime << " s" << std::endl;

    Simulator::Stop(Seconds(stopTime));
    Simulator::Run();
    Simulator::Destroy();
    return 0;
}
