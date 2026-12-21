/**
 * Tools of Kali Linux's default set that a user asks about by name. The
 * generator reports which have a tldr page, so the gap is known: a tool
 * without one gets no manual (its man page has to come from a Kali machine).
 */
export const KALI = [
  "nmap", "masscan", "hydra", "john", "hashcat", "sqlmap", "nikto", "gobuster", "dirb", "ffuf", "wfuzz",
  "aircrack-ng", "airmon-ng", "airodump-ng", "aireplay-ng", "msfconsole", "msfvenom", "searchsploit", "netcat", "nc",
  "ncat", "socat", "tcpdump", "wireshark", "tshark", "ettercap", "bettercap", "responder", "enum4linux", "smbclient",
  "smbmap", "crackmapexec", "netexec", "impacket-secretsdump", "evil-winrm", "hping3", "arp-scan", "netdiscover",
  "nbtscan", "dnsenum", "dnsrecon", "fierce", "theharvester", "whatweb", "wpscan", "sslscan", "sslyze", "testssl.sh",
  "burpsuite", "zaproxy", "medusa", "ncrack", "cewl", "crunch", "hashid", "hash-identifier", "binwalk", "foremost",
  "exiftool", "steghide", "volatility", "radare2", "gdb", "ghidra", "strings", "ltrace", "strace", "macchanger",
  "proxychains", "tor", "openvpn", "reaver", "wifite", "kismet", "recon-ng", "amass", "subfinder", "nuclei",
  "feroxbuster", "dirsearch",
] as const;
