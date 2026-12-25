/* Auto-extracted AWDL ABI from UniXNU/Ath12kWifi include/nw_abi.h */
#ifndef NW_AWDL_ABI_H
#define NW_AWDL_ABI_H
#define NW_WIFI_AWDL_MAX_PEERS 16
struct nw_wifi_awdl_peer_info {
  uint8_t mac[6];
  int8_t rssi_dbm;
  uint8_t version;
  uint8_t devclass;
  uint8_t pad;
  uint16_t aw_seq;
  uint32_t last_freq_mhz;
  uint32_t age_ms;
  uint32_t metric;
};
struct nw_wifi_awdl_status {
  uint8_t enabled;
  uint8_t sync_enabled;
  uint8_t is_master;
  uint8_t ch6_active;
  uint32_t oper_mode;
  uint32_t current_freq_mhz;
  uint8_t self_mac[6];
  uint8_t master_mac[6];
  uint8_t sync_mac[6];
  uint8_t peer_count;
  uint8_t escalated;
  uint16_t dist_to_master;
  uint32_t self_metric;
  uint32_t master_metric;
  uint32_t master_counter;
  uint32_t tx_psf, tx_mif, rx_psf, rx_mif;
  uint32_t tx_data, rx_data, rx_dropped;
  uint8_t chanseq[16];
  struct nw_wifi_awdl_peer_info peers[NW_WIFI_AWDL_MAX_PEERS];
};
struct nw_wifi_awdl_action_meta {
  uint8_t src_mac[6];
  uint8_t dst_mac[6];
  uint8_t bssid[6];
  int8_t rssi_dbm;
  uint8_t subtype;
  uint32_t freq_mhz;
  uint64_t rx_ts_us;
};
struct nw_wifi_awdl_events {
  void (*rx)(const uint8_t *eth, size_t len);
  void (*state_changed)(const struct nw_wifi_awdl_status *status);
  void (*bt_coex_changed)(int ch6_active);
  void (*action_rx)(const struct nw_wifi_awdl_action_meta *meta,
                    const uint8_t *action_body, size_t len);
};
void nw_wifi_awdl_set_events(const struct nw_wifi_awdl_events *ev);
int nw_wifi_awdl_configure(int enable, uint32_t oper_mode, const uint8_t *mac_override);
int nw_wifi_awdl_tx(const uint8_t *eth, size_t len);
void nw_wifi_awdl_status_get(struct nw_wifi_awdl_status *out);
int nw_wifi_awdl_set_chanseq(const uint16_t *freqs_mhz, size_t count);
void nw_wifi_awdl_sleep_quiesce(void);
int nw_wifi_awdl_tx_action(const uint8_t *dst_mac, uint32_t freq_mhz,
                           const uint8_t *action_body, size_t len);
int nw_wifi_awdl_set_service_tlvs(const uint8_t *tlvs, size_t len);
void nw_awdl_set_offchan_tx_params(uint32_t dw0, uint32_t dw1);
int nw_awdl_get_offchan_tx_params(uint32_t *dw0, uint32_t *dw1);
struct nw_awdl_dp_stats {
  uint32_t dp_mode;
  uint32_t vdev_active;
  uint32_t vdev_freq_mhz;
  uint32_t vdev_bw_mhz;
  uint32_t peers;
  uint64_t tcl_tx_ok;
  uint64_t tcl_tx_err;
  uint64_t tcl_compl_ok;
  uint64_t tcl_compl_fail;
  uint32_t last_pkt_type;
  uint32_t last_mcs;
  uint32_t last_sgi;
  uint32_t ba_req_rx;
  uint32_t ba_resp_tx;
  uint32_t ba_req_tx;
  uint32_t ba_resp_rx;
};
void nw_awdl_set_dp_mode(uint32_t mode);
uint32_t nw_awdl_get_dp_mode(void);
void nw_awdl_get_dp_stats(struct nw_awdl_dp_stats *out);
#endif
