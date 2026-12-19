#include <assert.h>
#include "usbh_core.h"
#include "usbh_hub.h"

static unsigned ports, releases, events;
#define _usbh_hub_get_hub_descriptor(h,buf) ((h)->hub_desc.bNbrPorts=ports,0)
#define _usbh_hub_get_hub_ss_descriptor(h,buf) ((h)->hub_ss_desc.bNbrPorts=ports,0)
#define parse_hub_descriptor(d,n) ((void)0)
#define parse_hub_ss_descriptor(d,n) ((void)0)
#define usbh_hub_set_depth(h,d) 0
#define usbh_hub_get_portstatus(h,p,s) 0
#define usbh_hub_set_feature(h,p,f) 0
#define usbh_kill_urb(u) ((void)0)
#define usbh_submit_urb(u) ((void)0)
#define usbh_hub_thread_wakeup(h) (++events)
#define usb_osal_timer_create(...) ((void *)1)
#define usb_osal_timer_start(t) ((void)0)
#define usb_osal_timer_delete(t) ((void)0)
#define usb_osal_msleep(t) ((void)0)
#define cherryusb_printf(...) ((void)0)
#include "hub.inc"

void usbh_hubport_release(struct usbh_hubport *child)
{
    assert(child->parent && child->port == ++releases);
}

int main(void)
{
    static struct usbh_bus bus;
    static struct usbh_hubport parent = {.bus=&bus};
    parent.config.intf[0].altsetting[0].ep[0].ep_desc.bEndpointAddress = 0x81;
    ports = 9;
    for (int i=0; i<2; ++i) {
        parent.speed = i ? USB_SPEED_SUPER : USB_SPEED_HIGH;
        assert(usbh_hub_connect(&parent, 0) < 0);
        assert(parent.self && !parent.self->nports);
        usbh_hub_disconnect(&parent, 0);
        assert(!parent.self && !releases && !g_devinuse);
    }
    ports = 8;
    assert(!usbh_hub_connect(&parent, 0));
    struct usbh_hub *hub = parent.self;
    hub_int_timeout(hub);
    assert(hub->intin_urb.transfer_buffer_length == 2);
    hub->int_buffer[1] = 1;
    hub_int_complete_callback(hub, 2);
    assert(events == 1);
    hub_int_timeout(hub);
    hub_int_complete_callback(hub, 1);
    assert(events == 2 && !hub->int_buffer[1]);
    usbh_hub_disconnect(&parent, 0);
    assert(releases == 8 && !g_devinuse);
    return 0;
}
