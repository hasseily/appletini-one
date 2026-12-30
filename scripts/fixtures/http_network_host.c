/* Exercise the actual foreground engine with a W5100S register model.
 * Only time, SD, MMIO and NIC access are replaced. TLS is the real library. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define COMMON_H
static uint32_t slot_mask;
#define REG_READ(addr) ((void)(addr),slot_mask)
#define REG_WRITE(addr,value) ((void)(addr),slot_mask=(value))
#include "../../ps_sources/frontend/http_service.c"

uint64_t host_time;
#ifndef HTTP_HOST_FAKE_SD
/* Network-state cases must never need first-use entropy or touch storage. */
int http_entropy_sample(uint8_t out[HTTP_SEED_BYTES]) { (void)out; return -1; }
int http_entropy_seed(uint8_t out[HTTP_SEED_BYTES]) { (void)out; return -1; }
void http_entropy_status(http_entropy_stats_t *out)
{ memset(out,0,sizeof(*out));out->result=HTTP_ENTROPY_UNAVAILABLE; }
const char *http_entropy_result_name(int result) { (void)result;return "fixture unavailable"; }
#endif
static uint8_t ir[4], socket_state, tx_layout;
static unsigned ir_reads, rx_reads, closes, connects, sends, clear_flags;
static unsigned tx_bytes;
static uint8_t dns_wire[520];
static uint16_t rx_available;
static int last_packet;
static int fail_ir, counter_changing, delay_dns_close;
static uint8_t host_dns[4];
void uart_puts(uint32_t uart,const char *text) { (void)uart;(void)text; }
static uint8_t ftp_sharing;
uint8_t ftp_sd_service_active(void) { return ftp_sharing; }
int usb_sdd_service_active(void) { return 1; }
void net_service_reset(void) {}
uint32_t net_service_json_max_us(void) { return 0; }
uint16_t uthernet2_w5100_socket_reg(uint8_t socket,uint16_t offset)
{ return (uint16_t)(0x400U+0x100U*socket+offset); }
int uthernet2_read_reg(uint16_t address,uint8_t *out)
{
    if (address == W5100_REG_TMSR) { *out = tx_layout; return 0; }
    assert((address&255)==W5100_SN_IR);
    ++ir_reads;
    if(fail_ir)return -1;
    *out=ir[(address-0x400U)/0x100U];return 0;
}
int uthernet2_write_reg(uint16_t address,uint8_t value)
{
    if (address == W5100_REG_TMSR) tx_layout = value;
    if((address&255)==W5100_SN_IR) {
        ir[(address-0x400U)/0x100U]&=(uint8_t)~value;++clear_flags;
    }
    return 0;
}
int uthernet2_w5100_socket_command(uint8_t socket,uint8_t command)
{
    if(command==W5100_CR_CLOSE) {
        ++closes;
        if (!(socket == SOCKET_DNS && delay_dns_close)) socket_state=W5100_SR_CLOSED;
    }
    if(command==4)++connects;
    if(command==W5100_CR_SEND)++sends;
    return 0;
}
int uthernet2_w5100_socket_status(uint8_t socket,uint8_t *out)
{
    if (socket == SOCKET_TCP && last_packet) {
        rx_available = last_packet;
        last_packet = 0;
        socket_state = W5100_SR_CLOSE_WAIT;
    }
    *out = socket == SOCKET_DNS && delay_dns_close ? UDP_READY : socket_state; return 0; }
/* These network-state cases model NIC access; separate controller tests
 * exercise the actual W5100S allocation/readback and wrap helpers. */
int uthernet2_w5100_set_rx_layout(uint8_t update_only)
{ (void)update_only;return 0; }
int uthernet2_w5100_read16_stable(uint16_t address,uint16_t *out)
{
    if (counter_changing) return UTHERNET2_COUNTER_CHANGING;
    assert((address&255)==W5100_SN_RX_RSR);++rx_reads;*out=rx_available;return 0;
}
int uthernet2_w5100_read16(uint16_t a,uint16_t *out) { (void)a;*out=0;return 0; }
int uthernet2_w5100_write16(uint16_t a,uint16_t value) { (void)a;(void)value;return 0; }
int uthernet2_read_block(uint16_t a,uint8_t *out,uint16_t n) { (void)a;memset(out,0,n);return 0; }
int uthernet2_write_block(uint16_t a,const uint8_t *p,uint16_t n) { (void)a;(void)p;(void)n;return 0; }
int uthernet2_w5100_socket_ring_read(uint8_t s,uint16_t a,uint8_t *p,uint16_t n)
{ assert((s==SOCKET_DNS || s==SOCKET_TCP) && a+n<=sizeof(dns_wire));memcpy(p,dns_wire+a,n);return 0; }
int uthernet2_w5100_socket_ring_write(uint8_t s,uint16_t a,const uint8_t *p,uint16_t n)
{ (void)a;assert(s==SOCKET_DNS&&p[0]==0x12&&p[1]==0x34);tx_bytes+=n;return 0; }
int uthernet2_claim(uthernet2_owner_t owner) { (void)owner; return 0; }
void uthernet2_release(uthernet2_owner_t owner) { (void)owner; }
void uthernet2_cached_dns(uint8_t dns[4]) { memcpy(dns,host_dns,4); }
int uthernet2_test_owned(uthernet2_test_result_t *out) { return uthernet2_test(out); }
int uthernet2_read_config_owned(uthernet2_network_config_t *out)
{ memset(out,0,sizeof(*out));memcpy(out->dns,host_dns,sizeof(host_dns));return 0; }
int uthernet2_restore_network_config(const uthernet2_network_config_t *saved)
{ memcpy(host_dns, saved->dns, sizeof(host_dns)); return 0; }
int uthernet2_test(uthernet2_test_result_t *out) { memset(out,0,sizeof(*out));return 0; }

static void setup(uint8_t state)
{
    memset(&g_http,0,sizeof(g_http));memset(ir,0,sizeof(ir));
    ir_reads=rx_reads=closes=connects=sends=clear_flags=tx_bytes=0;rx_available=0;fail_ir=0;
    host_time=1600000;slot_mask=0x94;socket_state=W5100_SR_CLOSED;
    g_http.status.state=state;g_http.owns_eth=(state!=HTTP_S_IDLE);g_http.saved_mask=0x96;
    g_http.deadline=30000000;g_http.dns_deadline=3000000;
    g_http.dns_id=0x1234;strcpy(g_http.url.host,"example.test");
    memcpy(g_http.dns,"\x0a\x11\x01\x11",4);
    mbedtls_ssl_init(&g_http.ssl);
}
static void failed(int result)
{
    http_status_t status;
    http_service_poll();http_service_status(&status);
    assert(status.state==HTTP_S_FAILED&&status.result==result);
    assert(!g_http.owns_eth&&slot_mask==0x96&&closes>=2&&clear_flags>=2);
    assert(!ir[0]&&!ir[1]);
    unsigned reads=ir_reads;http_service_poll();
    assert(ir_reads==reads); /* Final failure stops all further retries. */
}
static void dns_answer(int negative)
{
    memcpy(dns_wire,g_http.dns,4);dns_wire[4]=0;dns_wire[5]=53;
    int n=http_dns_query(g_http.url.host,g_http.dns_id,dns_wire+8,sizeof(dns_wire)-8);
    assert(n>0);dns_wire[10]=0x81;dns_wire[11]=(uint8_t)(negative?0x83:0x80);
    if(!negative) {
        static const uint8_t answer[]={0xC0,0x0C,0,1,0,1,0,0,0,60,0,4,10,17,1,17};
        dns_wire[15]=1;memcpy(dns_wire+8+n,answer,sizeof(answer));n+=sizeof(answer);
    }
    dns_wire[6]=(uint8_t)(n>>8);dns_wire[7]=(uint8_t)n;rx_available=(uint16_t)(n+8);
}
int main(void)
{
    http_request_t request = {.method="GET", .url="https://example.test/release", .retain=1};
    char *get[] = {"http", "get", "http://example.test/"};
    setup(HTTP_S_IDLE);
    for (unsigned ftp = 0; ftp < 2; ++ftp) {
        ftp_sharing = ftp;
        http_service_storage_busy(!ftp);
        assert(http_service_start_owned(&request,HTTP_OWNER_UPDATE)==HTTP_E_STORAGE_BUSY);
        assert(claim()==HTTP_E_STORAGE_BUSY && !g_http.owns_eth && !closes);
        assert(http_service_command(3,get,0) && !console.active);
    }
    ftp_sharing = 0;
    http_service_storage_busy(0);
    assert(!http_service_start_owned(&request,HTTP_OWNER_UPDATE));
    assert(!claim() && g_http.owns_eth && closes==4);
    assert(!release_ethernet());
    setup(HTTP_S_IDLE);
    assert(http_service_command(3,get,0) && console.active);
    console.active=0;
    puts("PASS SDD permits HTTP requests, Ethernet claim and console. USB and FTP SD sharing block all three.");

    setup(HTTP_S_READ);
    g_http.owner = HTTP_OWNER_NET;
    strcpy(g_http.headers,"X-App: private\r\nAuthorization: secret\r\n");
    strcpy(g_http.status.url,"http://example.test/start");
    assert(!http_url_parse(g_http.status.url, &g_http.url));
    delay_dns_close = 1; /* Pause before reconnecting. */
    const char *chain[] = {"http://example.test:80/a", "http://example.test:81/b", "http://example.test/c"};
    for (int i = 0; i < 3; ++i) {
        g_http.parser.status = 302;
        strcpy(g_http.parser.location, chain[i]);
        assert(redirect() == MBEDTLS_ERR_SSL_WANT_READ);
        assert(!strcmp(g_http.status.url, chain[i]));
        assert(http_request_build(&g_http.url,"GET",g_http.headers,0,g_http.strip_credentials,
                                  g_http.request,sizeof(g_http.request)) > 0);
        assert((strstr(g_http.request,"X-App:") != NULL) == !i);
        assert((strstr(g_http.request,"Authorization:") != NULL) == !i);
    }
    delay_dns_close = 0;
    /* Per-request setup must use boot-cached state. All SD stubs fail. */
    boot_prepared=0;assert(request_config()==HTTP_E_SEED);
    boot_prepared=1;prepare_error=HTTP_E_ARGUMENT;assert(request_config()==HTTP_E_ARGUMENT);
    prepare_error=0;g_http.crypto_ready=1;g_http.reseed_needed=0;
    memcpy(configured_dns,"\x08\x08\x08\x08",4);
    assert(!request_config()&&!memcmp(g_http.dns,configured_dns,4));
    g_http.reseed_needed=1;assert(request_config()==HTTP_E_SEED);
    g_http.reseed_needed=0;
    setup(HTTP_S_READ);
    socket_state = W5100_SR_ESTABLISHED;
    last_packet = 128;
    memset(dns_wire, 0x5a, 128);
    g_http.credit = 3;
    g_http.read_deadline = host_time + 1000;
    assert(socket_receive(NULL, g_http.receive, IO_CHUNK) == 128);
    assert(!memcmp(dns_wire, g_http.receive, 128));
    rx_available = 0;
    assert(socket_receive(NULL, g_http.receive, IO_CHUNK) == 0);
    socket_state = W5100_SR_CLOSED;
    assert(socket_receive(NULL, g_http.receive, IO_CHUNK) < 0);
    setup(HTTP_S_WRITE);
    g_http.request_length = 1;
    counter_changing = 1;
    http_service_poll();
    assert(g_http.status.state == HTTP_S_WRITE && !g_http.sent && !sends);
    setup(HTTP_S_DNS_WAIT);
    dns_answer(0);
    http_service_poll();
    assert(g_http.status.state == HTTP_S_DNS_WAIT && !closes);
    counter_changing = 0;
    delay_dns_close = 1;
    http_service_poll();
    assert(g_http.status.state == HTTP_S_OPEN && closes == 1);
    http_service_poll();
    assert(g_http.status.state == HTTP_S_OPEN && closes == 1 && g_http.owns_eth);
    delay_dns_close = 0;
    http_service_poll();
    assert(g_http.status.state == HTTP_S_CONNECT && closes == 1);
    setup(HTTP_S_DNS_WAIT);ir[1]=W5100_IR_TIMEOUT;http_service_poll();
    assert(g_http.status.state==HTTP_S_DNS_SEND&&ir_reads==1&&!rx_reads);
    assert(!ir[1]&&clear_flags==1&&!closes&&g_http.deadline==30000000);
    http_service_poll();assert(g_http.status.state==HTTP_S_DNS_WAIT&&sends==1&&tx_bytes>0);
    assert(g_http.dns_deadline==host_time+DNS_TIMEOUT);
    /* Several ARP failures can precede forwarding. A late reply still succeeds. */
    for(unsigned i=0;i<14;++i) {
        host_time+=1600000;ir[1]=W5100_IR_TIMEOUT;http_service_poll();
        assert(g_http.status.state==HTTP_S_DNS_SEND&&!ir[1]);http_service_poll();
        assert(g_http.status.state==HTTP_S_DNS_WAIT&&g_http.deadline==30000000);
    }
    host_time=29000000;dns_answer(0);http_service_poll();
    assert(g_http.status.state==HTTP_S_OPEN&&!memcmp(g_http.peer,"\x0a\x11\x01\x11",4));
    assert(!connects&&sends==15); /* DNS retries did not send HTTP data. */
    setup(HTTP_S_DNS_WAIT);host_time=30000000;ir[1]=W5100_IR_TIMEOUT;
    failed(HTTP_E_NETWORK_NOT_READY);
    setup(HTTP_S_DNS_WAIT);http_service_poll();
    assert(g_http.status.state==HTTP_S_DNS_WAIT&&ir_reads==1&&rx_reads==1&&!closes);
    host_time=3100000;http_service_poll();assert(g_http.status.state==HTTP_S_DNS_SEND&&!closes);
    http_service_poll();assert(sends==1&&g_http.dns_deadline==6100000);
    host_time=5000000;dns_answer(0);http_service_poll();assert(g_http.status.state==HTTP_S_OPEN);
    setup(HTTP_S_DNS_WAIT);dns_answer(1);failed(HTTP_E_DNS);
    setup(HTTP_S_DNS_WAIT);host_time=30000000;failed(HTTP_E_NETWORK_NOT_READY);
    setup(HTTP_S_DNS_WAIT);fail_ir=1;failed(HTTP_E_IO);
    setup(HTTP_S_DNS_WAIT);http_service_cancel();assert(g_http.status.result==HTTP_E_CANCELLED);
    setup(HTTP_S_CONNECT);ir[0]=W5100_IR_TIMEOUT;http_service_poll();
    assert(g_http.status.state==HTTP_S_OPEN&&!ir[0]&&closes==1&&clear_flags==2);
    assert(g_http.connect_at==host_time+CONNECT_RETRY_US&&g_http.deadline==30000000);
    http_service_poll();assert(closes==1&&!connects&&!sends); /* Cooperative backoff. */
    host_time+=CONNECT_RETRY_US;http_service_poll();assert(g_http.status.state==HTTP_S_CONNECT);
    socket_state=W5100_SR_INIT;http_service_poll();assert(connects==1);
    socket_state=W5100_SR_ESTABLISHED;strcpy(g_http.method,"POST");
    strcpy(g_http.url.path,"/");g_http.url.port=80;http_service_poll();
    assert(g_http.status.state==HTTP_S_WRITE&&!sends); /* Exactly one pending POST. */
    setup(HTTP_S_CONNECT);http_service_poll();assert(g_http.status.state==HTTP_S_OPEN);
    host_time=30000000;failed(HTTP_E_NETWORK_NOT_READY); /* Closed without TIMEOUT also bounded. */
    setup(HTTP_S_CONNECT);host_time=30000000;failed(HTTP_E_NETWORK_NOT_READY);
    setup(HTTP_S_CONNECT);socket_state=W5100_SR_INIT;http_service_poll();
    assert(g_http.status.state==HTTP_S_CONNECT&&connects==1&&g_http.sending);
    setup(HTTP_S_CONNECT);socket_state=W5100_SR_ESTABLISHED;
    strcpy(g_http.method,"GET");strcpy(g_http.url.host,"example.test");
    strcpy(g_http.url.path,"/");g_http.url.port=80;http_service_poll();
    assert(g_http.status.state==HTTP_S_WRITE&&g_http.request_length);
    setup(HTTP_S_WRITE);g_http.sending=1;ir[0]=W5100_IR_TIMEOUT;
    g_http.request_length=1;failed(HTTP_E_TIMEOUT); /* Established SEND unchanged. */
    puts("PASS W5100S DNS/connect retries, lost DNS reply, 30s deadline, cancellation, IO, cleanup and no POST replay");
    return 0;
}
