#ifndef AC79_LWIPOPTS_H
#define AC79_LWIPOPTS_H

/* FreeRTOS OS mode */
#define NO_SYS                          0
#define SYS_LIGHTWEIGHT_PROT            1

/* Use OSAL FreeRTOS SDRAM heap allocator */
#define MEM_LIBC_MALLOC                 1
#define MEMP_MEM_MALLOC                 1
#define MEM_ALIGNMENT                   4

/* Protocol enables */
#define LWIP_IPV4                       1
#define LWIP_IPV6                       0
#define LWIP_ETHERNET                   1
#define LWIP_ARP                        1
#define ETHARP_SUPPORT_STATIC_ENTRIES   0
#define LWIP_ICMP                       1
#define LWIP_IGMP                       0
#define LWIP_RAW                        1
#define LWIP_DHCP                       1
#define LWIP_AUTOIP                     0
#define LWIP_DNS                        1
#define LWIP_UDP                        1
#define LWIP_TCP                        1

/* High-level APIs */
#define LWIP_NETCONN                    1
#define LWIP_SOCKET                     1
#define LWIP_COMPAT_SOCKETS             1
#define LWIP_POSIX_SOCKETS_IO_NAMES     0
#define LWIP_PROVIDE_ERRNO              1
#define LWIP_SO_RCVTIMEO                1
#define LWIP_SO_SNDTIMEO                1
#define LWIP_SO_RCVBUF                  1

/* Netif & callbacks */
#define LWIP_NETIF_API                  1
#define LWIP_NETIF_STATUS_CALLBACK      1
#define LWIP_NETIF_LINK_CALLBACK        1
#define LWIP_NETIF_HOSTNAME             1
#define LWIP_NETIF_TX_SINGLE_PBUF       1
#define ETH_PAD_SIZE                    0

/* Buffers & TCP sizing */
#define PBUF_POOL_SIZE                  32
#define PBUF_POOL_BUFSIZE               1600
#define TCP_MSS                         1460
#define TCP_WND                         (8 * TCP_MSS)
#define TCP_SND_BUF                     (8 * TCP_MSS)
#define TCP_SND_QUEUELEN                ((4 * TCP_SND_BUF) / TCP_MSS)
#define LWIP_WND_SCALE                  0

/* Thread & mailbox settings (stack sizes in bytes, converted in sys_thread_new) */
#define TCPIP_THREAD_NAME               "tcpip_thread"
#define TCPIP_THREAD_STACKSIZE          8192
#define TCPIP_THREAD_PRIO               20
#define TCPIP_MBOX_SIZE                 64

#define DEFAULT_THREAD_STACKSIZE        4096
#define DEFAULT_THREAD_PRIO             12
#define DEFAULT_RAW_RECVMBOX_SIZE       16
#define DEFAULT_UDP_RECVMBOX_SIZE       32
#define DEFAULT_TCP_RECVMBOX_SIZE       32
#define DEFAULT_ACCEPTMBOX_SIZE         16

/* Statistics & debug */
#define LWIP_STATS                      0
#define LWIP_STATS_DISPLAY              0
#define LWIP_CHECKSUM_CTRL_PER_NETIF    0

#endif /* AC79_LWIPOPTS_H */
