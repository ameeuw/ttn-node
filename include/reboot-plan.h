#ifndef REBOOT_PLAN_H_
#define REBOOT_PLAN_H_

// What happens after a reboot, and where does the user find the board afterwards?
//
// WiFi settings are applied at boot. A phone or laptop that configures a fresh board sits on
// the board's own access point; after the reboot the board joins the configured network, the
// access point drops (it comes back on that network's channel) and the phone returns to its
// usual WiFi. A page that only says "the page reconnects automatically" leaves the user alone
// at that point, so the web UI shows these steps before and after the reboot request
// (GET/POST /api/reboot, web.h).
//
// Pure logic without Arduino, unit-tested on the host (test/test_reboot_plan,
// `pio test -e native`).

#include <string>
#include <vector>

struct RebootPlanInput
{
    bool viaAp = false;    // the request came in through the board's own access point
    std::string apSsid;    // access point name after the reboot (saved setting)
    std::string apSsidNow; // access point name in use now ("" = unknown: taken as unchanged)
    std::string staSsid;   // network joined after the reboot (saved setting), "" = none
    std::string hostname;  // hostname after the reboot (saved setting): http://<hostname>.local
    std::string apIp;      // address of the board on its access point (192.168.4.1)
    bool display = false;  // the board shows its station IP address on a display
};

// Short sentences for the user, in the order they matter.
inline std::vector<std::string> rebootPlan(const RebootPlanInput &in)
{
    std::vector<std::string> out;
    const std::string &apNow = in.apSsidNow.empty() ? in.apSsid : in.apSsidNow;
    const bool renamed = apNow != in.apSsid;
    const std::string apUrl = "http://" + in.apIp + "/";
    const std::string renamedText = renamed ? " After the restart it is called '" + in.apSsid + "'." : "";

    if (in.staSsid.empty())
    {
        out.push_back("The board restarts with its own access point '" + in.apSsid +
                      "' only: no WiFi network to join is set.");
        if (in.viaAp)
            out.push_back("The access point '" + apNow + "' is gone for a few seconds." + renamedText +
                          " If your phone or computer leaves it, connect to '" + in.apSsid +
                          "' again and open " + apUrl + ".");
        else
            out.push_back("After the restart it can only be reached through that access point, at " + apUrl + ".");
        return out;
    }

    out.push_back("The board restarts and joins the WiFi network '" + in.staSsid + "'.");
    if (in.viaAp)
        out.push_back("The access point '" + apNow +
                      "' drops during the restart, and your phone or computer will probably switch back to its "
                      "usual WiFi: this page then no longer reaches the board." + renamedText);
    out.push_back(std::string(in.viaAp ? "Connect to '" + in.staSsid + "' and open " : "Afterwards the board is at ") +
                  "http://" + in.hostname + ".local/ or its IP address" +
                  (in.display ? " (shown on the board's display)." : " (see the device list of your router)."));
    out.push_back("If the board cannot join '" + in.staSsid + "' (wrong password, out of range), connect to its access point '" +
                  in.apSsid + "' and open " + apUrl + ": the access point stays on.");
    return out;
}

#endif
