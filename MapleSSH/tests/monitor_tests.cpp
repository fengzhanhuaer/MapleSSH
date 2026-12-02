#include "monitor_client.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace maple;

namespace {
void Require(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}
}

int main() {
    try {
        MonitorAccumulator acc;
        const char* sample1 = R"RAW(===HOST===
Linux 6.6.44-generic x86_64
prod-node-01
===UPTIME===
2592000.42 5000000.00
0.17 0.22 0.27 1/245 19023
===CPU===
cpu  1000 0 500 8500 0 0 0 0 0 0
cpu0 500 0 250 4250 0 0 0 0 0 0
cpu1 500 0 250 4250 0 0 0 0 0 0
===MEM===
MemTotal:        4194304 kB
MemFree:         1048576 kB
MemAvailable:    3145728 kB
Buffers:          102400 kB
Cached:           946176 kB
SwapTotal:       2097152 kB
SwapFree:        1572864 kB
===NET===
Inter-|   Receive                                                |  Transmit
 face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed
    lo: 9999999    1000    0    0    0     0          0         0  9999999    1000    0    0    0     0       0          0
 ens17: 1000000    2000    0    0    0     0          0         0   500000    1500    0    0    0     0       0          0
docker0: 555555     100    0    0    0     0          0         0   555555     100    0    0    0     0       0          0
===DF===
Filesystem     1024-blocks     Used Available Capacity Mounted on
/dev/vda1         20971520  5242880  15728640      25% /
tmpfs              2097152        0   2097152       0% /dev/shm
/dev/vdb1        104857600 52428800  52428800      50% /data
===PS===
  PID %CPU   RSS COMMAND
 1024 12.5 102400 nginx
 2048  3.2  51200 postgres
  PID %CPU   RSS COMMAND
 1024 12.5 102400 nginx
 3072  0.0 524288 mysqld
===DOCKER===
a1b2c3d4e5f67890	web-gateway	nginx:1.27-alpine	running	Up 5 days	0.0.0.0:443->443/tcp
f0e1d2c3b4a59876	redis-cache	redis:7-alpine	exited	Exited (0) 3 hours ago	
===DOCKER_STATS===
a1b2c3d4e5f67890	2.35%	48.5MiB / 4GiB	1.18%	120MB / 85MB
)RAW";

        ParseMonitorOutput(sample1, 0.0, true, acc);
        Require(acc.snapshot.has_data, "sample1 has_data");
        Require(acc.snapshot.hostname == "prod-node-01", "hostname parsed");
        Require(acc.snapshot.cpu_cores == 2, "cpu cores parsed");
        Require(std::abs(acc.snapshot.mem_percent - 25.0) < 0.1, "mem 25% used");
        Require(std::abs(acc.snapshot.swap_percent - 25.0) < 0.1, "swap 25% used");
        Require(acc.snapshot.primary_interface == "ens17", "ens17 selected, lo/docker0 ignored");
        Require(acc.snapshot.mounts.size() == 2, "tmpfs filtered, / and /data kept");
        Require(acc.snapshot.mounts[0].mount_point == "/", "root mount sorted first");
        Require(acc.snapshot.processes.size() == 3 && acc.snapshot.processes[0].command == "nginx", "processes parsed and deduplicated across CPU+RSS lists");
        Require(acc.snapshot.docker_state == DockerState::Available && acc.snapshot.containers.size() == 2, "docker containers parsed");
        Require(acc.snapshot.containers[0].cpu_percent == "2.35%", "docker stats merged by container ID");

        const char* sample2 = R"RAW(===CPU===
cpu  1250 0 650 9100 0 0 0 0 0 0
===NET===
 ens17: 1204800    2100    0    0    0     0          0         0   602400    1600    0    0    0     0       0          0
)RAW";
        // Delta CPU: total +1000 (10000->11000), idle +600 (8500->9100) => busy 400 / 1000 = 40.0%
        // Delta Net over 2.0s: rx +204800 => 102400 B/s (100 KB/s), tx +102400 => 51200 B/s (50 KB/s)
        ParseMonitorOutput(sample2, 2.0, false, acc);
        Require(std::abs(acc.snapshot.cpu_percent - 40.0) < 0.05, "cpu delta 40%");
        Require(std::abs(acc.snapshot.net_rx_bytes_per_sec - 102400.0) < 1.0, "rx rate delta");
        Require(std::abs(acc.snapshot.net_tx_bytes_per_sec - 51200.0) < 1.0, "tx rate delta");
        Require(acc.snapshot.containers.size() == 2, "docker state preserved when non-docker tick runs");
        Require(FormatUnixPermissions(0755, true, false) == "drwxr-xr-x", "drwxr-xr-x permissions");
        Require(FormatUnixPermissions(0600, false, false) == "-rw-------", "-rw------- permissions");

        std::cout << "monitor_tests PASS\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
