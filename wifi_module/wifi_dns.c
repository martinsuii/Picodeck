// ****************************************************************************
//
//              PicoDeck WiFi module - captive-portal DNS responder
//
//   Listens on UDP 53 and, while the hotspot is active, resolves any A query
//   to 192.168.4.1. Queries are ignored in station mode, so the normal DNS
//   client path is unaffected. One packet is handled at a time without
//   allocations; the static buffer is reused across calls.
//
// ****************************************************************************

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "pico/cyw43_arch.h"
#include "lwip/udp.h"
#include "lwip/pbuf.h"
#include "lwip/ip_addr.h"
#include "lwip/ip4_addr.h"
#include "lwip/prot/dns.h"

#include "wifi_ap.h"
#include "wifi_dns.h"

#define DNS_PORT 53

static struct udp_pcb *dns_pcb;

// Returns the offset just past the question section, or -1 when malformed.
static int dns_question_end(const uint8_t *pkt, int len)
{
    int off = 12;
    bool ended = false;
    while (off < len) {
        uint8_t l = pkt[off];
        if (l == 0) {
            off++;
            ended = true;
            break;
        }
        if ((l & 0xC0) == 0xC0) {
            if (off + 2 > len) return -1;
            off += 2;
            ended = true;
            break;
        }
        if (l & 0xC0) return -1;                // reserved label type
        if (l > 63 || off + 1 + l > len) return -1;
        off += 1 + l;
    }
    if (!ended || off + 4 > len) return -1;
    return off + 4;                             // qtype + qclass
}

static void dns_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                     const ip_addr_t *addr, u16_t port)
{
    (void)arg; (void)pcb;
    if (!p) return;
    if (!wifi_ap_active()) { pbuf_free(p); return; }

    uint8_t dns_pkt[320];   // header + max question name (255) + qtype/class
    int len = p->tot_len > (int)sizeof(dns_pkt) ? (int)sizeof(dns_pkt) : (int)p->tot_len;
    if (len < 12) { pbuf_free(p); return; }
    pbuf_copy_partial(p, dns_pkt, (u16_t)len, 0);
    pbuf_free(p);

    // Only standard queries (QR clear, opcode 0).
    if (dns_pkt[2] & 0x80) return;
    if ((dns_pkt[2] & 0x78) != 0) return;
    int qdcount = (dns_pkt[4] << 8) | dns_pkt[5];
    if (qdcount < 1) return;

    int qend = dns_question_end(dns_pkt, len);
    if (qend < 0) return;

    int qtype = (dns_pkt[qend - 4] << 8) | dns_pkt[qend - 3];
    bool answer_a = (qtype == DNS_RRTYPE_A || qtype == DNS_RRTYPE_ANY);

    // Build the reply in place on top of the query.
    dns_pkt[2] = (uint8_t)(0x80 | (dns_pkt[2] & 0x01));  // QR=1, copy RD
    dns_pkt[3] = 0x80;                                   // RA=1, rcode=0
    dns_pkt[4] = 0; dns_pkt[5] = 1;                      // one question
    dns_pkt[6] = 0; dns_pkt[7] = answer_a ? 1 : 0;       // answers
    dns_pkt[8] = 0; dns_pkt[9] = 0;                      // authority
    dns_pkt[10] = 0; dns_pkt[11] = 0;                    // additional

    int o = qend;
    if (answer_a) {
        if (o + 16 > (int)sizeof(dns_pkt)) return;
        dns_pkt[o++] = 0xC0; dns_pkt[o++] = 0x0C;        // pointer to question name
        dns_pkt[o++] = 0; dns_pkt[o++] = DNS_RRTYPE_A;
        dns_pkt[o++] = 0; dns_pkt[o++] = DNS_RRCLASS_IN;
        dns_pkt[o++] = 0; dns_pkt[o++] = 0; dns_pkt[o++] = 0; dns_pkt[o++] = 60;
        dns_pkt[o++] = 0; dns_pkt[o++] = 4;
        dns_pkt[o++] = 192; dns_pkt[o++] = 168;
        dns_pkt[o++] = 4;   dns_pkt[o++] = 1;
    }

    struct pbuf *pb = pbuf_alloc(PBUF_TRANSPORT, (u16_t)o, PBUF_RAM);
    if (!pb) return;
    pbuf_take(pb, dns_pkt, (u16_t)o);
    udp_sendto(dns_pcb, pb, addr, port);
    pbuf_free(pb);
}

void wifi_dns_start(void)
{
    if (dns_pcb) return;
    dns_pcb = udp_new_ip_type(IPADDR_TYPE_V4);
    if (!dns_pcb) return;
    if (udp_bind(dns_pcb, IP_ANY_TYPE, DNS_PORT) != ERR_OK) {
        udp_remove(dns_pcb);
        dns_pcb = NULL;
        return;
    }
    udp_recv(dns_pcb, dns_recv, NULL);
}

void wifi_dns_stop(void)
{
    if (!dns_pcb) return;
    udp_remove(dns_pcb);
    dns_pcb = NULL;
}
