//
//  main.cpp
//  ambed
//
//  Created by Jean-Luc Deltombe (LX3JL) on 13/04/2017.
//  Copyright © 2015 Jean-Luc Deltombe (LX3JL). All rights reserved.
//
// ----------------------------------------------------------------------------
//    This file is part of ambed.
//
//    xlxd is free software: you can redistribute it and/or modify
//    it under the terms of the GNU General Public License as published by
//    the Free Software Foundation, either version 3 of the License, or
//    (at your option) any later version.
//
//    xlxd is distributed in the hope that it will be useful,
//    but WITHOUT ANY WARRANTY; without even the implied warranty of
//    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//    GNU General Public License for more details.
//
//    You should have received a copy of the GNU General Public License
//    along with Foobar.  If not, see <http://www.gnu.org/licenses/>.
// ----------------------------------------------------------------------------

#include "main.h"
#include "ctimepoint.h"
#include "cambeserver.h"
#include "cudpsocket.h"
#include "cconfig.h"

#include "syslog.h"
#include <sys/stat.h>
#include <atomic>
#include <csignal>
#include <cstring>

// set by SIGTERM / SIGINT (systemctl stop/restart) so main() can return and
// the static destructors run: threads stop and the FTDI handles get closed
static std::atomic<bool> g_bRun(true);
static void OnStopSignal(int) { g_bRun = false; }

////////////////////////////////////////////////////////////////////////////////////////
// global objects


////////////////////////////////////////////////////////////////////////////////////////
// function declaration


int main(int argc, const char * argv[])
{
#ifdef RUN_AS_DAEMON
    
    // redirect cout, cerr and clog to syslog
    syslog::redirect cout_redir(std::cout);
    syslog::redirect cerr_redir(std::cerr);
    syslog::redirect clog_redir(std::clog);
    
    //Fork the Parent Process
    pid_t pid, sid;
    pid = ::fork();
    //pid = ::vfork();
    if ( pid < 0 )
    {
        exit(EXIT_FAILURE);
    }
    
    // We got a good pid, Close the Parent Process
    if (pid > 0)
    {
        exit(EXIT_SUCCESS);
    }
    
    // Change File Mask
    ::umask(0);
    
    //Create a new Signature Id for our child
    sid = ::setsid();
    if (sid < 0)
    {
        exit(EXIT_FAILURE);
    }
    
    // Change Directory
    // If we cant find the directory we exit with failure.
    if ( (::chdir("/")) < 0)
    {
        exit(EXIT_FAILURE);
    }
    
    // Close Standard File Descriptors
    close(STDIN_FILENO);
    close(STDOUT_FILENO);
    close(STDERR_FILENO);
    
#endif
    
    // check arguments. The listen IP used to be a positional argument and is
    // now LISTEN_IP in ambed.ini; accept either form for backward compatibility
    // (e.g. multi-reflector launches ambed with the IP as argv[1]).
    if ( argc > 2 )
    {
        std::cout << "Usage: ambed [ambed.ini | listen-ip]" << std::endl;
        std::cout << "example: ambed /ambed/ambed.ini" << std::endl;
        std::cout << "The listen IP can also be set as LISTEN_IP in ambed.ini" << std::endl;
        return 1;
    }

    // one argument: an IP sets the listen address directly, otherwise it is an ini path
    std::string listenIp;
    if ( argc == 2 )
    {
        if ( g_Config.IsValidIp(argv[1]) )
            listenIp = argv[1];
        else
            g_Config.Load(argv[1]);
    }

    // initialize ambeserver. A listen IP given on the command line wins over
    // LISTEN_IP from ambed.ini (backward compatibility with the old arg form).
    if ( listenIp.empty() )
        listenIp = g_Config.GetListenIp();
    g_AmbeServer.SetListenIp(CIp(listenIp.c_str()));

    // and let it run
    std::cout << "Starting AMBEd " << VERSION_MAJOR << "." << VERSION_MINOR << "." << VERSION_REVISION << std::endl << std::endl;
    if ( !g_AmbeServer.Start() )
    {
        std::cout << "Error starting AMBEd" << std::endl;
        exit(EXIT_FAILURE);
    }
    std::cout << "AMBEd started and listening on " << g_AmbeServer.GetListenIp() << ":" << g_Config.GetListenPort() << std::endl;

    // Log DSCP status once at startup
    CUdpSocket::LogDscpStatus();

    // run until systemd stops us. A plain SIGTERM kills the process without
    // running destructors, so catch it and return from main() instead.
    struct sigaction sa;
    ::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = OnStopSignal;
    ::sigaction(SIGTERM, &sa, NULL);
    ::sigaction(SIGINT, &sa, NULL);

    int iSecs = 0;
    while ( g_bRun )
    {
        CTimePoint::TaskSleepFor(1000);
        if ( ++iSecs >= CONFIG_RELOAD_PERIOD )
        {
            iSecs = 0;
            g_Config.Reload();
        }
    }
    std::cout << "Stopping AMBEd" << std::endl;
    return 0;
}
