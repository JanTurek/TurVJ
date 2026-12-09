/* osc.c - see osc.h. */
#include "osc.h"

#include "../core/osc_map.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PACKETS_PER_FRAME 64
#define PACKET_CAP 2048 /* one packet, bundles included; larger ones are cut */

struct tv_osc {
    int fd;
    tv_osc_map map;
};

tv_osc *tv_osc_open(int port)
{
    tv_osc *o = calloc(1, sizeof *o);
    if (!o) {
        return NULL;
    }
    o->fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (o->fd < 0) {
        fprintf(stderr, "turvj: OSC: cannot create a UDP socket\n");
        free(o);
        return NULL;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((unsigned short)port);
    if (bind(o->fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr, "turvj: OSC: cannot bind UDP port %d\n", port);
        close(o->fd);
        free(o);
        return NULL;
    }
    int flags = fcntl(o->fd, F_GETFL, 0);
    if (flags < 0 || fcntl(o->fd, F_SETFL, flags | O_NONBLOCK) != 0) {
        fprintf(stderr, "turvj: OSC: cannot make the socket non-blocking\n");
        close(o->fd);
        free(o);
        return NULL;
    }
    tv_osc_map_init(&o->map);
    tv_osc_declare_all(&o->map);
    return o;
}

void tv_osc_close(tv_osc *o)
{
    if (o) {
        close(o->fd);
        free(o);
    }
}

void tv_osc_poll(tv_osc *o, tv_app *app, double now)
{
    if (!o) {
        return;
    }
    for (int i = 0; i < MAX_PACKETS_PER_FRAME; i++) {
        unsigned char buf[PACKET_CAP];
        ssize_t n = recvfrom(o->fd, buf, sizeof buf, 0, NULL, NULL);
        if (n < 0) {
            break; /* nothing waiting */
        }
        if (n == 0) {
            continue; /* an empty datagram: skip it, do not end the poll */
        }
        tv_osc_msg msgs[TV_OSC_MAX_MSGS];
        int k = tv_osc_decode(buf, (int)n, msgs, TV_OSC_MAX_MSGS);
        for (int j = 0; j < k; j++) {
            if (tv_osc_map_apply(&o->map, &msgs[j], &app->ctl, now)) {
                /* After every message, not once per batch: two freeze toggles
                 * in one poll must each keep engine time consistent. */
                tv_app_after_control(app, now);
            }
        }
    }
}
