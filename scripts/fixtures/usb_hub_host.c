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
static int submit_result;
static unsigned timers, clears;
static int submit(struct usbh_urb *urb) {
    urb->errorcode = -USB_ERR_BUSY;
    return submit_result;
}
#define usbh_submit_urb submit
static int clear_halt(struct usb_setup_packet *s) {
    assert(s->bmRequestType == 2 && s->bRequest == 1 && !s->wLength);
    assert(s->wIndex == 0x81 && !s->wValue);
    ++clears;
    return 0;
}
#define usbh_control_transfer(port,setup,buf) clear_halt(setup)
#define usbh_hub_thread_wakeup(h) (++events)
#define usb_osal_timer_create(...) ((void *)1)
#define usb_osal_timer_start(t) (++timers)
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
    struct root_probe *probe = &root_probe[0];
    for (unsigned n = 1; n <= 5; n++) {
        root_probe_done(probe, n * 10000, true);
        assert(!root_probe_due(probe, n * 10000 + 999));
        assert(root_probe_due(probe, n * 10000 + (500U << n)) == (n < 5));
    }
    assert(!root_probe_due(probe, 600000));
    root_probe_done(probe, 600000, false);
    assert(root_probe_due(probe, 601000));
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
    unsigned prior = timers;
    hub_int_complete_callback(hub, 0);
    assert(timers == prior + 1);
    submit_result = -USB_ERR_NOMEM;
    hub_int_timeout(hub);
    assert(!hub->intin_urb.errorcode && timers == prior + 2);
    static struct usb_setup_packet setup;
    parent.connected = true;
    parent.setup = &setup;
    parent.ep0_urb.hcpriv = &bus;
    hub->intin_urb.data_toggle = 1;
    hub_int_complete_callback(hub, -USB_ERR_STALL);
    assert(events == 3 && hub_recover_stall(hub) && !clears);
    parent.ep0_urb.hcpriv = NULL;
    hub_int_timeout(hub);
    assert(events == 4 && hub_recover_stall(hub) && clears == 1 && !hub->intin_urb.data_toggle);
    submit_result = 0;
    hub_int_timeout(hub);
    hub_int_complete_callback(hub, 2);
    assert(events == 5);
    hub_int_complete_callback(hub, -USB_ERR_STALL);
    prior = timers;
    usbh_hub_disconnect(&parent, 0);
    hub_int_timeout(hub);
    assert(prior == timers && clears == 1);
    assert(releases == 8 && !g_devinuse);
    return 0;
}
