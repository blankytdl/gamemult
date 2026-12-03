#!/usr/bin/env python3
"""LIVE check of the "already runs Goldberg" (adopt) path over a VIRTUAL NETWORK.
 1. GameLink's own compat::Install (adopt_probe) configures two copies of a Unity game package (name, Steam ID, LAN peers) - the same code the service runs.
 2. The generated settings folder is dropped next to the REAL emulator library (Linux build) of two players.
 3. Each player runs in its own network namespace; they only reach each other through a virtual link (100.77.0.0/16, like the GameLink adapter):
    direct  = one veth link (broadcast crosses)
    routed  = through a router namespace that does NOT forward broadcasts (like the L3 Wintun adapter: only unicast reaches the other side)
    control = routed again but WITHOUT custom_broadcasts.txt (must fail: proves the file GameLink writes is what makes it work)
 Needs root, python3 + pyroute2, g++, openssl headers, curl, nsenter. Linux only. PLUGINS_DIR=<folder with Game_Data/Plugins ...> uses a real package instead of the synthetic one."""
import os, shutil, subprocess, sys, time, textwrap
from pyroute2 import IPRoute, netns
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
W = os.environ.get("GBE_LIVE_DIR", "/tmp/gbe_live_w"); os.makedirs(W, exist_ok=True); os.chdir(W)
TAG = "release-2026_09_27"; LINUX_SHA = "f3e08366fb8052e55d9ca29ef5bb1f80afb66d59e96879e5900aac8a6d86c7b9"
def sh(c, **k): return subprocess.run(c, shell=True, check=True, text=True, **k)
def need(): 
    if not os.path.exists("emu.tar.bz2"): sh(f"curl -fsSL -o emu.tar.bz2 https://github.com/Detanup01/gbe_fork/releases/download/{TAG}/emu-linux-release.tar.bz2")
    sh(f"echo '{LINUX_SHA}  emu.tar.bz2' | sha256sum -c - >/dev/null")
    if not os.path.isdir("emu"): os.makedirs("emu"); sh("tar xjf emu.tar.bz2 -C emu")
    if not os.path.isdir("src"): sh(f"curl -fsSL -o src.tgz https://codeload.github.com/Detanup01/gbe_fork/tar.gz/refs/tags/{TAG} && mkdir src && tar xzf src.tgz -C src --strip-components=1")
need()
SDK = f"{W}/src/sdk"
INC = os.environ.get("SSL_INC", "")
sh(f"g++ -std=c++17 -O1 -w -I{SDK} -I{SDK}/steam -o game {HERE}/gbe_live_game.cpp -L{W}/emu/release/regular/x64 -lsteam_api -Wl,-rpath,'$ORIGIN'")
sh(f"g++ -std=c++17 -O1 -w -I{ROOT}/compat/include -I{ROOT}/transport/include {INC} -o adopt_probe {HERE}/adopt_probe.cpp {ROOT}/compat/src/compat.cpp {ROOT}/compat/src/gbe_interfaces.cpp {ROOT}/transport/src/identity.cpp {ROOT}/transport/src/json.cpp {os.environ.get('SSL_LIB','-lcrypto')} -lpthread")
GBE_WIN = os.path.join(ROOT, "compat", "gbe", "x64", "steam_api64.dll")
def make_package(dst):
    shutil.rmtree(dst, ignore_errors=True)
    if os.environ.get("PLUGINS_DIR"): shutil.copytree(os.environ["PLUGINS_DIR"], dst + "/Game_Data/Plugins"); open(dst + "/Game.exe", "w").write("exe"); return
    p = dst + "/Game_Data/Plugins/x86_64"; os.makedirs(p + "/Steam_Settings"); os.makedirs(p + "/UserData/7/480")
    shutil.copy(GBE_WIN, p + "/steam_api64.dll"); open(p + "/steam_appid.txt", "w").write("480")
    open(p + "/Steam_Settings/configs.user.ini", "w", newline="").write("[user::general]\r\naccount_name=packaged\r\naccount_steamid=76561197960265735")
    open(p + "/Steam_Settings/configs.app.ini", "w", newline="").write("[app::cloud_save::general]\r\ncreate_default_dir=1\r\n"); open(dst + "/Game.exe", "w").write("exe")
PEERS = ["100.77.255.255", "100.77.0.1"]   # what the service writes: the virtual broadcast + the host (always .1)
def configure(tag, name, key):
    make_package(f"{W}/pkg{tag}"); out = sh(f"./adopt_probe {W}/pkg{tag} {name} {key} {' '.join(PEERS)}", capture_output=True).stdout; print(textwrap.indent(out.strip(), f"   [adopt {tag}] "))
    base = [r for r, d, f in os.walk(f"{W}/pkg{tag}") if os.path.basename(r).lower() == "steam_settings"][0]
    inst = f"{W}/inst{tag}"; shutil.rmtree(inst, ignore_errors=True); os.makedirs(inst)
    shutil.copy(f"{W}/emu/release/regular/x64/libsteam_api.so", inst); shutil.copy(W + "/game", inst)
    shutil.copytree(base, inst + "/steam_settings")      # Windows is case-insensitive (Steam_Settings); the Linux build wants the lower-case name
    appid = [open(os.path.join(r, "steam_appid.txt")).read().strip() for r, d, f in os.walk(f"{W}/pkg{tag}") if "steam_appid.txt" in f][0]
    open(inst + "/steam_appid.txt", "w").write(appid); shutil.rmtree(f"{W}/home{tag}", ignore_errors=True); os.makedirs(f"{W}/home{tag}")
    return inst
def mk_ns(names):
    for n in names:
        if n in netns.listnetns(): netns.remove(n)
        netns.create(n)
def nsconf(ns, ifn, addr, plen):
    import ipaddress
    from pyroute2 import NetNS
    brd = str(ipaddress.ip_network(f"{addr}/{plen}", strict=False).broadcast_address)   # a real adapter has one; the emulator sends nothing custom without a broadcast-capable interface
    n = NetNS(ns); idx = n.link_lookup(ifname=ifn)[0]; n.addr("add", index=idx, address=addr, prefixlen=plen, broadcast=brd)
    n.link("set", index=idx, state="up"); lo = n.link_lookup(ifname="lo")[0]; n.link("set", index=lo, state="up"); n.close()
def route(ns, dst, plen, gw):
    from pyroute2 import NetNS
    n = NetNS(ns); n.route("add", dst=dst, dst_len=plen, gateway=gw); n.close()
def run_pair(label, instA, instB, host_wait=60, client_wait=70):
    envA = f"XDG_DATA_HOME={W}/homeA"; envB = f"XDG_DATA_HOME={W}/homeB"
    def start(ns, inst, env, role, logf, to):
        return subprocess.Popen(f"cd {inst} && nsenter --net=/var/run/netns/{ns} env {env} timeout {to} ./game {role} > {logf} 2>&1", shell=True)
    h = start("gl_a", instA, envA, "host", f"{W}/{label}_host.log", host_wait); time.sleep(4)
    c = start("gl_b", instB, envB, "client", f"{W}/{label}_client.log", client_wait); crc = c.wait(); hrc = h.wait()
    ok = crc == 0 and hrc == 0
    for who in ("host", "client"): print(textwrap.indent(open(f"{W}/{label}_{who}.log").read().strip(), f"   [{label} {who}] "))
    return ok
def topo_direct():
    mk_ns(["gl_a", "gl_b"]); ipr = IPRoute(); ipr.link("add", ifname="va", kind="veth", peer={"ifname": "vb"})
    ipr.link("set", index=ipr.link_lookup(ifname="va")[0], net_ns_fd="gl_a"); ipr.link("set", index=ipr.link_lookup(ifname="vb")[0], net_ns_fd="gl_b"); ipr.close()
    nsconf("gl_a", "va", "100.77.0.1", 16); nsconf("gl_b", "vb", "100.77.0.2", 16)
def topo_routed():
    mk_ns(["gl_a", "gl_b", "gl_r"]); ipr = IPRoute()
    ipr.link("add", ifname="va", kind="veth", peer={"ifname": "ra"}); ipr.link("add", ifname="vb", kind="veth", peer={"ifname": "rb"})
    for ifn, ns in (("va", "gl_a"), ("ra", "gl_r"), ("vb", "gl_b"), ("rb", "gl_r")): ipr.link("set", index=ipr.link_lookup(ifname=ifn)[0], net_ns_fd=ns)
    ipr.close(); nsconf("gl_a", "va", "100.77.0.1", 24); nsconf("gl_r", "ra", "100.77.0.254", 24); nsconf("gl_b", "vb", "100.77.1.2", 24); nsconf("gl_r", "rb", "100.77.1.254", 24)
    route("gl_a", "100.77.0.0", 16, "100.77.0.254"); route("gl_b", "100.77.0.0", 16, "100.77.1.254")
    sh("nsenter --net=/var/run/netns/gl_r sh -c 'echo 1 > /proc/sys/net/ipv4/ip_forward'")
def main():
    results = {}
    instA = configure("A", "HostPlayer", "a"); instB = configure("B", "ClientPlayer", "b")
    print("== 1) direct virtual link (broadcast crosses)"); topo_direct(); results["direct"] = run_pair("direct", instA, instB)
    print("== 2) routed virtual network, broadcasts do NOT cross (like an L3 adapter)"); topo_routed(); results["routed"] = run_pair("routed", instA, instB)
    print("== 3) control: routed, but WITHOUT custom_broadcasts.txt (expected to FAIL)")
    for i in (instA, instB): os.remove(i + "/steam_settings/custom_broadcasts.txt")
    results["control_fails_as_expected"] = not run_pair("control", instA, instB, host_wait=40, client_wait=45)
    for n in ("gl_a", "gl_b", "gl_r"):
        if n in netns.listnetns(): netns.remove(n)
    print("\nRESULTS:", results); print("VLAN LIVE TEST:", "PASS" if all(results.values()) else "FAIL"); return 0 if all(results.values()) else 1
if __name__ == "__main__": sys.exit(main())
