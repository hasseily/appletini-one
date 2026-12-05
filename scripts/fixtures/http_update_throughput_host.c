/* Actual HTTP engine/ring/poll/redirect/restoration with deterministic NIC. */
#define main pipeline_fixture_main
#include "online_update_perf_host.c"
#undef main

static uint8_t pattern(size_t at){return (uint8_t)(at*17+(at>>3));}
static void begin_owner(uint8_t who)
{
    assert(!g_http.owns_eth);memset(&g_http,0,sizeof g_http);mbedtls_ssl_init(&g_http.ssl);
    memset(registers,0,sizeof registers);slot_mask=2;layout=layout_fail=0;
    enforce_layout_closed=enforce_guest_layout=1;rx_cost_us=0;host_time=1000000;
    http_request_t request={"http://192.0.2.1/blob","GET","",NULL,0,0};
    if (who == HTTP_OWNER_COGS) {
        request.url = "https://a2cogs.com/disks/search?q=&p=2";
        request.retain = 1;
    }
    assert(!http_service_start_owned(&request,who));assert(!claim()&&!(slot_mask&2U));
    g_http.status.state=HTTP_S_OPEN;memset(g_http.peer,1,sizeof g_http.peer);
    assert(!step());assert(g_http.status.state==HTTP_S_CONNECT);
    /* Every owner gets the 8 KiB socket and immediate ACKs. */
    assert(registers[0x400+W5100_SN_MR]==0x21);
    assert(layout==1U);
    g_http.url.tls = 0; /* The fixture supplies the decrypted HTTP response. */
    g_http.status.state=HTTP_S_READ;registers[0x400+W5100_SN_SR]=W5100_SR_ESTABLISHED;
    http_parser_init(&g_http.parser,0,UINT32_MAX);
}
static void response(size_t n)
{
    char header[128];int h=snprintf(header,sizeof header,"HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n",n);
    free(wire);wire=malloc((size_t)h+n);assert(wire);memcpy(wire,header,(size_t)h);
    for(size_t i=0;i<n;++i)wire[h+i]=pattern(i);wire_n=(size_t)h+n;wire_at=rx_pointer=0;
}
static void ring_case(uint8_t who)
{
    begin_owner(who);response(400003);
    size_t capacity=HTTP_STREAM_BYTES;
    g_http.ring_at=capacity-19;
    for(unsigned i=0;i<100;++i){size_t before=wire_at;http_service_poll();if(wire_at==before&&g_http.ring_count)break;}
    size_t chunk=HTTP_IO_BYTES;
    assert(g_http.ring_count>capacity-chunk&&g_http.ring_count<=capacity&&http_service_active());size_t stalled=wire_at;
    for(unsigned i=0;i<4;++i)http_service_poll();assert(wire_at==stalled);
    http_service_poll_budget(0);assert(wire_at==stalled);
    uint8_t out[65537];size_t at=0;
    for(unsigned i=0;i<20000&&(http_service_active()||g_http.ring_count);++i) {
        size_t maximum=i%3==0?17:i%3==1?4093:sizeof out;
        assert(!http_service_read_owned(who==HTTP_OWNER_UPDATE?HTTP_OWNER_NET:HTTP_OWNER_UPDATE,out,maximum));
        size_t n=http_service_read_owned(who,out,maximum);
        for(size_t j=0;j<n;++j)assert(out[j]==pattern(at+j));at+=n;
        http_service_poll();assert(g_http.ring_count<=capacity);
    }
    assert(at==400003&&g_http.status.state==HTTP_S_DONE&&!g_http.owns_eth&&!layout&&(slot_mask&2U));
    assert(!http_service_release_owned(who));
}
static void check_catalog_recovery(void)
{
    const uthernet2_network_config_t active = {
        {2, 1, 2, 3, 4, 5}, {10, 4, 3, 2}, {255, 255, 255, 0}, {10, 4, 3, 1}, {9, 9, 9, 9}
    };
    network = active;
    begin_owner(HTTP_OWNER_COGS);
    response(200);
    counter_result = UTHERNET2_COUNTER_CHANGING;
    http_service_poll();
    assert(http_service_active() && wire_at == 0 && g_http.owns_eth);
    counter_result = -1;
    stuck_close = 0;
    close_error = -1;
    http_service_poll();
    assert(g_http.status.result == HTTP_E_IO && g_http.status.io_socket == 0);
    assert(strcmp(g_http.status.io_operation, "read RX count") == 0);
    assert(strcmp(g_http.status.cleanup_operation, "close socket") == 0 && g_http.status.cleanup_socket == 0);
    assert(http_service_cancel_owned(HTTP_OWNER_COGS) == HTTP_E_IO);
    slot_mask = http_service_filter_slot_mask(0xa7U);
    assert(slot_mask == 0xa5U && !resets);
    host_time += RESTORE_GRACE_US;
    http_service_poll();
    assert(resets == 1 && g_http.owns_eth && memcmp(&active, &network, sizeof active));
    host_time += W5100_RESET_WAIT_US;
    restore_error = 1;
    http_service_poll();
    assert(g_http.owns_eth && slot_mask == 0xa5U && strstr(g_http.status.cleanup_operation, "network"));
    host_time += RESTORE_GRACE_US;
    restore_error = 0;
    http_service_poll();
    assert(!g_http.owns_eth && !g_http.status.ethernet_restore_pending && slot_mask == 0xa7U);
    assert(http_service_getowner() == HTTP_OWNER_NONE && !layout && resets == 1);
    assert(registers[W5100_REG_TMSR] == W5100_SOCKET_MEM_4_2_1_1 && !memcmp(&active, &network, sizeof active));

    /* A delayed CLOSE after a complete page keeps the body available. Poll
     * the outstanding command, then release without resetting the chip. */
    counter_result = 0;
    begin_owner(HTTP_OWNER_COGS);
    response(200);
    stuck_close = 0;
    close_error = 0;
    unsigned commands = close_commands[0];
    http_service_poll();
    assert(g_http.status.state == HTTP_S_DONE && g_http.status.ethernet_restore_pending);
    size_t length;
    const uint8_t *page = http_service_retained_owned(HTTP_OWNER_COGS, &length);
    assert(page && length == 200 && page[199] == pattern(199));
    http_service_poll();
    assert(g_http.owns_eth && close_commands[0] == commands + 1U);
    registers[0x400 + W5100_SN_SR] = W5100_SR_CLOSED;
    http_service_poll();
    assert(!g_http.owns_eth && slot_mask == 2 && !layout && resets == 1);
    assert(!http_service_cancel_owned(HTTP_OWNER_COGS));
    stuck_close = -1;
    puts("PASS catalog counter retry, read and close errors, one reset, network readback gate and delayed CLOSE");
}

int main(void)
{
    assert(http_service_filter_slot_mask(0xa7U)==0xa7U);
    ring_case(HTTP_OWNER_NET);ring_case(HTTP_OWNER_UPDATE);
    check_catalog_recovery();
    begin_owner(HTTP_OWNER_UPDATE);response(300000);rx_cost_us=50;
    unsigned before=rx_calls;http_service_poll_budget(120);assert(rx_calls-before>=1&&rx_calls-before<=3);
    assert(!http_service_cancel_owned(HTTP_OWNER_UPDATE)&&!layout&&(slot_mask&2U));
    begin_owner(HTTP_OWNER_NET);response(400000);before=rx_calls;http_service_poll_budget(120);assert(rx_calls==before);
    http_service_poll();assert(rx_calls-before>=1&&rx_calls-before<=32&&rx_max<=4096);
    /* TLS reads a whole record in one call chain. The first read of a poll
     * always runs; a later read stops when the slice is over. */
    uint8_t piece[4096];rx_cost_us=1500;
    g_http.credit=32;g_http.read_calls=0;g_http.read_deadline=host_time+2000;
    assert(socket_receive(NULL,piece,sizeof piece)==4096);
    assert(socket_receive(NULL,piece,sizeof piece)==4096);
    assert(socket_receive(NULL,piece,sizeof piece)==MBEDTLS_ERR_SSL_WANT_READ&&g_http.credit==30);
    g_http.read_calls=0;assert(socket_receive(NULL,piece,sizeof piece)==4096);
    rx_cost_us=0;assert(!http_service_cancel_owned(HTTP_OWNER_NET));

    begin_owner(HTTP_OWNER_UPDATE);response(10);layout_fail=1;
    slot_mask=http_service_filter_slot_mask(0xa7U);assert(slot_mask==0xa5U&&(g_http.saved_mask&2U));
    slot_mask=http_service_filter_slot_mask(0xa5U);assert(slot_mask==0xa5U&&!(g_http.saved_mask&2U));
    assert(http_service_cancel_owned(HTTP_OWNER_UPDATE)==HTTP_E_IO);
    assert(g_http.status.ethernet_restore_pending&&g_http.owns_eth&&g_http.owner==HTTP_OWNER_UPDATE&&!(slot_mask&2U));
    http_request_t other={"http://192.0.2.2/","GET","",NULL,0,0};assert(http_service_start(&other)==HTTP_E_BUSY);
    http_service_poll();assert(g_http.owner==HTTP_OWNER_UPDATE&&!(slot_mask&2U));
    slot_mask=http_service_filter_slot_mask(0xc7U);assert(slot_mask==0xc5U&&(g_http.saved_mask&2U));
    layout_fail=0;http_service_poll();assert(!g_http.owns_eth&&!g_http.status.ethernet_restore_pending&&g_http.owner==HTTP_OWNER_NONE&&!layout&&slot_mask==0xc7U);
    begin_owner(HTTP_OWNER_UPDATE);slot_mask=http_service_filter_slot_mask(0x81U);
    assert(!http_service_cancel_owned(HTTP_OWNER_UPDATE)&&slot_mask==0x81U&&!layout);

    for(unsigned scenario=0;scenario<3;++scenario) {
        begin_owner(HTTP_OWNER_UPDATE);
        mbedtls_memory_buffer_alloc_init(tls_heap,sizeof tls_heap);mbedtls_ctr_drbg_init(&g_http.drbg);
        mbedtls_ctr_drbg_set_entropy_len(&g_http.drbg,HTTP_SEED_BYTES);memset(g_http.entropy,0x63,sizeof g_http.entropy);
        assert(!mbedtls_ctr_drbg_seed(&g_http.drbg,entropy,NULL,(const uint8_t *)"redirect",8));
        g_http.dns[0]=8;layout_fail=(scenario==1);
        if (scenario == 2) { stuck_close = 0; close_error = 0; }
        const char *redirect_text="HTTP/1.1 302 Found\r\nLocation: http://other.test/final\r\nContent-Length: 0\r\n\r\n";
        free(wire);wire_n=strlen(redirect_text);wire=malloc(wire_n);assert(wire);memcpy(wire,redirect_text,wire_n);wire_at=rx_pointer=0;
        http_service_poll();
        if (scenario == 2) {
            http_status_t status;
            http_service_status(&status);
            assert(status.state == HTTP_S_PREPARE && !status.headers_ready && !status.status && g_http.owns_eth);
            assert(g_http.redirects == 1 && layout);
            registers[0x400 + W5100_SN_SR] = W5100_SR_CLOSED;
            stuck_close = -1;
            http_service_poll();
            assert(g_http.redirects == 1);
        }
        if(scenario==1) {
            assert(g_http.status.ethernet_restore_pending&&g_http.owns_eth&&!(slot_mask&2U));
            layout_fail=0;http_service_poll();assert(!g_http.owns_eth&&!layout&&(slot_mask&2U));
        } else assert(g_http.status.state==HTTP_S_DNS_OPEN&&!layout&&g_http.owns_eth&&!(slot_mask&2U));
        assert(!http_service_cancel_owned(HTTP_OWNER_UPDATE));crypto_reset();mbedtls_memory_buffer_alloc_free();
    }
    puts("PASS actual HTTP throughput groups: NET/UPDATE128KiB backpressure+2spanwrap, binary400003B, ownerisolation, budget0/clamped/noNETwork, readsliceafterfirstread, TCPmode21+8KiBallowners, cancelrestorefailurehold/retry, redirectDNSnormalmap+failurehold");
    return 0;
}
