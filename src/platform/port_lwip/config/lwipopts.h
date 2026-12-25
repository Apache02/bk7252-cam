#ifndef LWIPOPTS_H
#define LWIPOPTS_H

#include <stdint.h>

/* ---- OS integration ---- */
#define NO_SYS                  0
#define LWIP_TCPIP_CORE_LOCKING 1

/* ---- Memory ---- */
#define MEM_ALIGNMENT        4
/* Holds the queued TCP send data and the received packets alike. */
#define MEM_SIZE             (24 * 1024)
#define MEMP_NUM_PBUF        16
#define MEMP_NUM_TCP_SEG     32
/* lwIP's own cyclic timers, IGMP's among them, and SNTP's. */
#define MEMP_NUM_SYS_TIMEOUT 10
/* One netconn per socket: the DHCP server, the HTTP listener, its workers and
   the connections waiting for one, the RTSP listener and its session, and the
   WS-Discovery socket. */
#define MEMP_NUM_NETCONN 11
/* The HTTP, telnet and RTSP connections, with room for the ones in TIME_WAIT. */
#define MEMP_NUM_TCP_PCB 8

/* ---- TCP ---- */
/* The defaults (536-byte segments, two in flight) never raise a fast retransmit,
   so every lost segment stalls the stream until the retransmission timer. */
#define TCP_MSS     1460
/* Four segments still allow a fast retransmit, and leave more of MEM_SIZE for a
   second connection and the received packets. */
#define TCP_SND_BUF (4 * TCP_MSS)
/* Kept within what the pbuf pool can hold. */
#define TCP_WND     (2 * TCP_MSS)
/* The retransmission timeout floors at a few timer periods: with the default
   250 ms a segment that misses fast retransmit freezes the stream for 1.5 s. */
#define TCP_TMR_INTERVAL 50

/* ---- Buffers ---- */
#define PBUF_POOL_SIZE    8
#define PBUF_POOL_BUFSIZE 512

/* The DHCP server, the DHCP client, DNS, SNTP and WS-Discovery each hold one,
   and RTP over UDP two for each of its two tracks. */
#define MEMP_NUM_UDP_PCB 9

/* ---- Protocols ---- */
#define LWIP_ARP                  1
#define LWIP_IPV4                 1
#define LWIP_ICMP                 1
#define LWIP_RAW                  1
#define DEFAULT_RAW_RECVMBOX_SIZE 1
#define LWIP_UDP                  1
#define LWIP_TCP                  1
#define LWIP_DNS                  1
#define LWIP_DHCP                 1
/* WS-Discovery listens on a multicast group. */
#define LWIP_IGMP 1

/* ---- DNS ---- */
/* The servers come from the DHCP lease. The table is the cache; every slot holds
   a whole name buffer, so both are cut down from the defaults. */
#define DNS_TABLE_SIZE      2
#define DNS_MAX_NAME_LENGTH 128
/* No random source port: that one opens a UDP PCB per query, and there are only
   four of them. */
#define LWIP_DNS_SECURE (LWIP_DNS_SECURE_RAND_XID | LWIP_DNS_SECURE_NO_MULTIPLE_OUTSTANDING)

/* ---- SNTP ---- */
/* Only an application that builds lwIP's sntp.c has to define sntp_set_system_time(). */
#define SNTP_SERVER_DNS  1
#define SNTP_MAX_SERVERS 1
#define SNTP_SET_SYSTEM_TIME(sec) sntp_set_system_time(sec)
#ifdef __cplusplus
extern "C"
#endif
void sntp_set_system_time(uint32_t sec);

/* ---- Loopback ---- */
#define LWIP_HAVE_LOOPIF        1
#define LWIP_LOOPBACK_MAX_PBUFS 8
#define LWIP_NETIF_LOOPBACK     1

/* ---- Stats / Debug ---- */
#define LWIP_STATS 0
#define LWIP_DEBUG 0

/* ---- Callbacks ---- */
#define LWIP_NETIF_STATUS_CALLBACK 1
#define LWIP_NETIF_LINK_CALLBACK   1

/* ---- Socket / Netconn API ---- */
/* netifapi_* is how a thread that is not the tcpip thread touches a netif. */
#define LWIP_NETIF_API      1
#define LWIP_NETCONN        1
#define LWIP_SOCKET         1
#define LWIP_COMPAT_SOCKETS 1
#define LWIP_SO_RCVTIMEO    1
#define LWIP_SO_SNDTIMEO    1
/* Lets a server notice a client that vanished without closing. */
#define LWIP_TCP_KEEPALIVE 1
/* SO_REUSEADDR: a server can bind again while its closed connections are in TIME_WAIT. */
#define SO_REUSE 1

/* ---- FreeRTOS sys_arch ---- */
#define LWIP_FREERTOS_THREAD_STACKSIZE_IS_STACKWORDS 1
#define TCPIP_THREAD_NAME                            "tcpip"
#define TCPIP_THREAD_STACKSIZE                       512
#define TCPIP_THREAD_PRIO                            3
#define TCPIP_MBOX_SIZE                              16
#define DEFAULT_UDP_RECVMBOX_SIZE                    8
#define DEFAULT_TCP_RECVMBOX_SIZE                    8
#define DEFAULT_ACCEPTMBOX_SIZE                      8
#define DEFAULT_THREAD_STACKSIZE                     256

#define LWIP_NETIF_HOSTNAME 1

#endif /* LWIPOPTS_H */
