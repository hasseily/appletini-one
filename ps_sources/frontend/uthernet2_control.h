#ifndef UTHERNET2_CONTROL_H
#define UTHERNET2_CONTROL_H

#include <stddef.h>
#include <stdint.h>

#define UTHERNET2_MAC_LEN 6U
#define UTHERNET2_IPV4_LEN 4U

#define W5100_REG_MR             0x0000U
#define W5100_MR_RESET           0x80U
#define W5100_RESET_WAIT_US      10000U

/* Default shared W5100S 4+2+1+1 KB socket-memory layout. HTTP can change
 * the RX sizes while it owns all four sockets. */
#define W5100_REG_RMSR           0x001AU
#define W5100_REG_TMSR           0x001BU
#define W5100_SOCKET_MEM_4_2_1_1 0x06U

#define W5100_SN_MR              0x00U
#define W5100_SN_CR              0x01U
#define W5100_SN_IR              0x02U
#define W5100_SN_SR              0x03U
#define W5100_SN_PORT            0x04U
#define W5100_SN_DIPR            0x0CU
#define W5100_SN_RXBUF_SIZE      0x1EU
#define W5100_SN_TX_FSR          0x20U
#define W5100_SN_TX_WR           0x24U
#define W5100_SN_RX_RSR          0x26U
#define W5100_SN_RX_RD           0x28U

#define W5100_SN_MR_TCP          0x01U
#define W5100_SN_MR_ND           0x20U
#define W5100_SN_MR_MACRAW_MF    0x44U
#define W5100_CR_OPEN            0x01U
#define W5100_CR_LISTEN          0x02U
#define W5100_CR_DISCON          0x08U
#define W5100_CR_CLOSE           0x10U
#define W5100_CR_SEND            0x20U
#define W5100_CR_RECV            0x40U
#define W5100_IR_CON             0x01U
#define W5100_IR_DISCON          0x02U
#define W5100_IR_RECV            0x04U
#define W5100_IR_TIMEOUT         0x08U
#define W5100_IR_SENDOK          0x10U
#define W5100_SR_CLOSED          0x00U
#define W5100_SR_INIT            0x13U
#define W5100_SR_LISTEN          0x14U
#define W5100_SR_ESTABLISHED     0x17U
#define W5100_SR_CLOSE_WAIT      0x1CU

typedef struct {
    uint8_t mac[UTHERNET2_MAC_LEN];
    uint8_t ip[UTHERNET2_IPV4_LEN];
    uint8_t subnet[UTHERNET2_IPV4_LEN];
    uint8_t gateway[UTHERNET2_IPV4_LEN];
    uint8_t dns[UTHERNET2_IPV4_LEN];
} uthernet2_network_config_t;

typedef struct {
    uint8_t version;
    uint8_t physr;
    uint8_t link_up;
    uthernet2_network_config_t config;
} uthernet2_test_result_t;

void uthernet2_default_config(uthernet2_network_config_t *config);
uint8_t uthernet2_mac_is_valid(const uint8_t mac[UTHERNET2_MAC_LEN]);
/* CPU0 polls these clients cooperatively. Only the current owner may use
 * raw registers, socket operations and the _owned helpers. */
typedef enum {
    ETH_FREE, ETH_DHCP, ETH_HTTP, ETH_FTP, ETH_DIAG
} uthernet2_owner_t;
int uthernet2_claim(uthernet2_owner_t owner);
void uthernet2_release(uthernet2_owner_t owner);
void uthernet2_cached_dns(uint8_t dns[4]);
int uthernet2_read_config_owned(uthernet2_network_config_t *config);
int uthernet2_test_owned(uthernet2_test_result_t *result);
int uthernet2_read_reg(uint16_t addr, uint8_t *value);
int uthernet2_write_reg(uint16_t addr, uint8_t value);
int uthernet2_read_block(uint16_t addr, uint8_t *dst, uint16_t len);
int uthernet2_write_block(uint16_t addr, const uint8_t *src, uint16_t len);
uint16_t uthernet2_w5100_socket_reg(uint8_t socket, uint16_t offset);
int uthernet2_w5100_read16(uint16_t addr, uint16_t *value);
/* Retry a moving counter later. A negative result means a register read failed. */
#define UTHERNET2_COUNTER_CHANGING 1
int uthernet2_w5100_read16_stable(uint16_t addr, uint16_t *value);
int uthernet2_w5100_write16(uint16_t addr, uint16_t value);
int uthernet2_w5100_socket_command(uint8_t socket, uint8_t command);
int uthernet2_w5100_socket_status(uint8_t socket, uint8_t *status);
/* W5100S only; caller owns Ethernet and all four sockets must be CLOSED.
 * UPDATE gives S0 all 8 KiB RX and disables S1..3 RX; normal is 4+2+1+1.
 * A failure can leave a partial configuration: restore normal successfully
 * before returning Ethernet to the Apple. TX allocation is never changed. */
int uthernet2_w5100_set_rx_layout(uint8_t update_only);
int uthernet2_w5100_socket_ring_read(uint8_t socket,
                                     uint16_t pointer,
                                     uint8_t *dst,
                                     uint16_t len);
int uthernet2_w5100_socket_ring_write(uint8_t socket,
                                      uint16_t pointer,
                                      const uint8_t *src,
                                      uint16_t len);
int uthernet2_read_network_config(uthernet2_network_config_t *config);
int uthernet2_write_network_config(const uthernet2_network_config_t *config);
/* Restore a register snapshot, including a previously unconfigured interface. */
int uthernet2_restore_network_config(const uthernet2_network_config_t *saved);
int uthernet2_test(uthernet2_test_result_t *result);
int uthernet2_dhcp_start(const uint8_t mac[UTHERNET2_MAC_LEN],
                         const uthernet2_network_config_t *initial,
                         char *detail,
                         size_t detail_len);
/* Returns 0 while pending, 1 after a lease is acquired, and -1 on failure. */
int uthernet2_dhcp_poll(uthernet2_network_config_t *lease,
                        char *detail,
                        size_t detail_len);
void uthernet2_dhcp_cancel(void);
int uthernet2_dhcp_acquire(const uint8_t mac[UTHERNET2_MAC_LEN],
                           uthernet2_network_config_t *lease,
                           char *detail,
                           size_t detail_len);

#endif
