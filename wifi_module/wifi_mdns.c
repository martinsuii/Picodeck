// ****************************************************************************
//
//                 PicoDeck WiFi module - minimal mDNS responder
//
//   Answers A queries for "picopad.local" on UDP 5353 (224.0.0.251).
//   No malloc, no allocations per packet; the reply is built on the stack.
//
// ****************************************************************************

#include <string.h>
#include <strings.h>
#include <stdbool.h>

#include "pico/cyw43_arch.h"
#include "lwip/udp.h"
#include "lwip/igmp.h"
#include "lwip/netif.h"
#include "lwip/ip4_addr.h"

#include "wifi_ap.h"
#include "wifi_mdns.h"

#define MDNS_PORT 5353
#define MDNS_HOST "picopad.local"

static struct udp_pcb *mdns_pcb;
static ip4_addr_t mdns_group;
static bool joined_sta;
static bool joined_ap;

static bool name_is_host(const char *pkt, int len, int off)
{
    char name[40];
    int o = 0;
    while (off < len && pkt[off] && o < (int)sizeof(name) - 1)
    {
        int l = (unsigned char)pkt[off++];
        if (l & 0xC0) return false;             // compression in a question is not needed
        if (off + l > len) return false;
        if (o && o < (int)sizeof(name) - 1) name[o++] = '.';
        for (int i = 0; i < l && o < (int)sizeof(name) - 1; i++)
        {
            char c = pkt[off + i];
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            name[o++] = c;
        }
        off += l;
    }
    name[o] = 0;
    return strcmp(name, MDNS_HOST) == 0;
}

static void mdns_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                      const ip_addr_t *addr, u16_t port)
{
    (void)arg; (void)pcb;
    if (!p) return;
    uint8_t pkt[256];
    int len = p->tot_len > (int)sizeof(pkt) ? (int)sizeof(pkt) : (int)p->tot_len;
    pbuf_copy_partial(p, pkt, (u16_t)len, 0);
    pbuf_free(p);
    if (len < 12 + 5) return;

    // Only standard queries (QR bit clear).
    if (pkt[2] & 0x80) return;
    int qd = (pkt[4] << 8) | pkt[5];
    if (qd < 1) return;

    int off = 12;
    if (!name_is_host((const char*)pkt, len, off)) return;
    // Skip name to question type/class.
    while (off < len && pkt[off]) {
        if (pkt[off] & 0xC0) { off += 2; break; }
        off += 1 + pkt[off];
    }
    if (off < len && pkt[off] == 0) off++;
    if (off + 4 > len) return;
    int qtype = (pkt[off] << 8) | pkt[off + 1];
    int qclass = (pkt[off + 2] << 8) | pkt[off + 3];
    if (qtype != 1 && qtype != 255) return;

    char ipstr[16];
    ip4_addr_t answer;
    if (wifi_ap_active()) IP4_ADDR(&answer, 192, 168, 4, 1);
    else {
        const ip4_addr_t *a = netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA]);
        if (!a || ip4_addr_isany_val(*a)) return;
        answer = *a;
    }
    (void)ipstr;

    uint8_t out[128];
    int o = 0;
    out[o++] = pkt[0]; out[o++] = pkt[1];          // transaction id
    out[o++] = 0x84; out[o++] = 0x00;              // response, authoritative
    out[o++] = 0; out[o++] = 0;                    // questions
    out[o++] = 0; out[o++] = 1;                    // answers
    out[o++] = 0; out[o++] = 0; out[o++] = 0; out[o++] = 0;
    // name "picopad.local"
    out[o++] = 7; memcpy(out + o, "picopad", 7); o += 7;
    out[o++] = 5; memcpy(out + o, "local", 5); o += 5;
    out[o++] = 0;
    out[o++] = 0; out[o++] = 1;                    // A
    out[o++] = 0x80; out[o++] = 1;                 // IN, cache flush
    out[o++] = 0; out[o++] = 0; out[o++] = 0; out[o++] = 120; // TTL
    out[o++] = 0; out[o++] = 4;
    out[o++] = ip4_addr1(&answer);
    out[o++] = ip4_addr2(&answer);
    out[o++] = ip4_addr3(&answer);
    out[o++] = ip4_addr4(&answer);

    struct pbuf *pb = pbuf_alloc(PBUF_TRANSPORT, (u16_t)o, PBUF_RAM);
    if (!pb) return;
    pbuf_take(pb, out, (u16_t)o);

    // Reply to the requester. Normal mDNS clients listen on 5353 via multicast;
    // legacy unicast queries (source port != 5353) get a unicast reply.
    if (port != 5353)
        udp_sendto(mdns_pcb, pb, addr, port);
    else {
        ip_addr_t dst;
        IP_ADDR4(&dst, 224, 0, 0, 251);
        udp_sendto(mdns_pcb, pb, &dst, MDNS_PORT);
    }
    pbuf_free(pb);
    (void)qclass;
}

static void try_join(void)
{
    struct netif *sta = &cyw43_state.netif[CYW43_ITF_STA];
    struct netif *ap = &cyw43_state.netif[CYW43_ITF_AP];

    if (!joined_sta && netif_is_up(sta) && !ip4_addr_isany_val(*netif_ip4_addr(sta)))
    {
        if (igmp_joingroup(netif_ip4_addr(sta), &mdns_group) == ERR_OK)
            joined_sta = true;
    }
    if (!joined_ap && wifi_ap_active() && netif_is_up(ap))
    {
        if (igmp_joingroup(netif_ip4_addr(ap), &mdns_group) == ERR_OK)
            joined_ap = true;
    }
    if (joined_sta && !netif_is_up(sta))
    {
        igmp_leavegroup(netif_ip4_addr(sta), &mdns_group);
        joined_sta = false;
    }
    if (joined_ap && !wifi_ap_active())
    {
        igmp_leavegroup(netif_ip4_addr(ap), &mdns_group);
        joined_ap = false;
    }
}

void wifi_mdns_start(void)
{
    if (mdns_pcb) return;
    IP4_ADDR(&mdns_group, 224, 0, 0, 251);
    mdns_pcb = udp_new_ip_type(IPADDR_TYPE_V4);
    if (!mdns_pcb) return;
    if (udp_bind(mdns_pcb, IP_ADDR_ANY, MDNS_PORT) != ERR_OK)
    {
        udp_remove(mdns_pcb);
        mdns_pcb = NULL;
        return;
    }
    udp_recv(mdns_pcb, mdns_recv, NULL);
}

void wifi_mdns_stop(void)
{
    if (!mdns_pcb) return;
    udp_remove(mdns_pcb);
    mdns_pcb = NULL;
    joined_sta = joined_ap = false;
}

void wifi_mdns_poll(void)
{
    if (!mdns_pcb) return;
    try_join();
}
