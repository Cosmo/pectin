#include "sdio_bcm2712_dat1.hpp"
#include "wifi_native_registry.hpp"

#include "aes_accel.hpp"
#include "wifi_io80211_26b131.hpp"
#include "wifi_native_scan_worker.hpp"
#include "wifi_native_skywalk.hpp"
#include "wifi_native_wcl_join.hpp"
#include "wifi_native_wpa2.hpp"

inline void *operator new(size_t, void *memory) noexcept { return memory; }

namespace pectin::wifi::native {
namespace {

// A copy of the supplicant's result while the reply waits for the radio. The
// key fields have its sizes, the counter the six bytes CCMP uses.
struct PendingEapolReply {
    using Result = Wpa2Supplicant::Result;
    bool active;
    uint8_t frame[Wpa2Supplicant::kMaxReplyBytes];
    size_t frame_len;
    Wpa2Supplicant::Action action;
    uint8_t tk[sizeof(Result::tk)];
    uint8_t gtk[sizeof(Result::gtk)];
    uint8_t rsc[6];
    uint8_t gtk_index;
    bool have_gtk;
    unsigned attempts;
};

using IdentifyChip = bool (*)(sdio::Bcm2712Host &, Backplane &, WlanCores &, bool) noexcept;

struct NativeStation {
    sdio::Bcm2712Host host;
    sdio::Dat1Interrupt irq{host};
    Backplane bus{host};
    ControlLink radio{bus};
    MmioRegion firmware;
    FirmwareDescriptor descriptor{};
    IdentifyChip identify{};
    Wpa2Supplicant wpa2;
    PendingEapolReply pending_eapol{};
    uint8_t last_join_request[kWclAssociateBytes]{};
    bool have_last_join{};
    bool join_retry_pending{};
    uint8_t join_retries{};
    bool roam_pending{};
    uint64_t tx_ok{};
    uint64_t rx_ok{};
    uint64_t reported_us{};
    uint64_t reported_tx{};
    uint64_t reported_rx{};
    StationEndpoint endpoint;
    bool sleep_requested{};     // endpoint.lock protects these
    bool loses_firmware{};
    bool asleep{};
};

// Set while the worker runs.
NativeStation *running_station;

struct ScanDelivery {
    ScanEvents &events;
    const WclScanRequest &request;
    const EscanTarget &target;
    int16_t fallback_noise;
    unsigned seen;
    unsigned reported;
};

void post_assoc_failure(StationEndpoint &endpoint, uint16_t status, uint16_t reason, const uint8_t *bssid) noexcept {
    uint8_t assoc[kAssocEventBytes];
    write_assoc_event(assoc, status, reason, true, bssid);
    post_stock_scan_event(&endpoint.wcl, kMessageAssocComplete, {assoc, sizeof(assoc)});
    uint8_t set_ssid[kSetSsidEventBytes];
    write_set_ssid_event(set_ssid, status, reason, bssid);
    post_stock_scan_event(&endpoint.wcl, kMessageSetSsidComplete, {set_ssid, sizeof(set_ssid)});
    uint8_t connect[kConnectCompleteBytes];
    write_connect_complete_event(connect, status, reason, bssid);
    post_stock_scan_event(&endpoint.wcl, kMessageConnectComplete, {connect, sizeof(connect)});
}

void post_link_status(StationEndpoint &endpoint, const uint8_t *bssid, bool link_up, uint32_t reason) noexcept {
    uint8_t link[kLinkStatusIndBytes];
    write_link_status_ind(link, bssid, link_up, reason);
    post_stock_scan_event(&endpoint.wcl, kMessageLinkStatusInd, {link, sizeof(link)});
}

void post_link_quality(StationEndpoint &endpoint, const LinkQuality &link) noexcept {
    uint8_t report[kLinkQualityBytes];
    if (write_link_quality(report, link))
        post_stock_scan_event(&endpoint.wcl, kMessageLinkQuality, {report, sizeof(report)});
}

void post_assoc_success(StationEndpoint &endpoint, const uint8_t *bssid, bool send_connect_complete) noexcept {
    uint8_t assoc[kAssocEventBytes];
    write_assoc_event(assoc, 0, 0, true, bssid);
    post_stock_scan_event(&endpoint.wcl, kMessageAssocComplete, {assoc, sizeof(assoc)});
    uint8_t set_ssid[kSetSsidEventBytes];
    write_set_ssid_event(set_ssid, 0, 0, bssid);
    post_stock_scan_event(&endpoint.wcl, kMessageSetSsidComplete, {set_ssid, sizeof(set_ssid)});
    post_link_status(endpoint, bssid, true, 0);
    if (send_connect_complete) {
        uint8_t connect[kConnectCompleteBytes];
        write_connect_complete_event(connect, 0, 0, bssid);
        post_stock_scan_event(&endpoint.wcl, kMessageConnectComplete, {connect, sizeof(connect)});
    }
}

void post_connect_complete(StationEndpoint &endpoint, const uint8_t *bssid) noexcept {
    uint8_t connect[kConnectCompleteBytes];
    write_connect_complete_event(connect, 0, 0, bssid);
    post_stock_scan_event(&endpoint.wcl, kMessageConnectComplete, {connect, sizeof(connect)});
}

void post_deauth(StationEndpoint &endpoint, uint16_t reason, const uint8_t *bssid, bool is_deauth) noexcept {
    uint8_t deauth[kDeauthDisassocBytes];
    write_deauth_disassoc_event(deauth, reason, bssid, is_deauth);
    post_stock_scan_event(&endpoint.wcl, kMessageDeauthDisassoc, {deauth, sizeof(deauth)});
    post_link_status(endpoint, bssid, false, reason);
}

[[gnu::cold, clang::minsize]] void read_firmware_channels(ControlLink &radio, FirmwareScanChannels &channels) noexcept {
    uint8_t country[12];
    if (radio.iovar(kGetIovar, "country", country, sizeof(country)))
        (void)read_firmware_country({country, sizeof(country)}, channels.country);

    uint8_t data[1536]; // BRCMF_DCMD_MEDLEN for firmware chanspec lists.
    if (!parse_firmware_scan_channels(radio.read_chanspecs(data, sizeof(data)), channels)) {
        klog("[pectin:wifi] native firmware channel list unavailable\n");
        return;
    }
    unsigned kept = 0, active = 0, dfs = 0;
    for (unsigned index = 0; index < channels.count; ++index) {
        auto channel = channels.entries[index];
        uint32_t info = 0;
        if (!radio.read_channel_info(channel.chanspec, info)) {
            klog("[pectin:wifi] native per_chan_info failed chanspec=%04x\n", channel.chanspec);
            channels.count = 0;
            return;
        }
        channel.flags = firmware_scan_flags(channel.flags, info);
        if (!channel.flags) continue;
        channels.entries[kept++] = channel;
        active += (channel.flags & kChannelActive) != 0;
        dfs += (channel.flags & kChannelDfs) != 0;
    }
    channels.count = kept;
    klog("[pectin:wifi] native firmware channels count=%u active=%u dfs=%u country=%s\n",
         kept, active, dfs, channels.country);
}

bool matches_scan(const ScanDelivery &delivery, const ScanBss &bss) noexcept {
    const auto &request = delivery.request;
    constexpr uint8_t broadcast[] = {255, 255, 255, 255, 255, 255};
    if (!matches_bssid(same_bytes(request.bssid, broadcast, sizeof(broadcast)) ? kAnyBssid : request.bssid,
                       bss.bssid)) return false;
    const auto band = (bss.chanspec & 0xc000u) == 0xc000u ? kChannel5Ghz : kChannel2Ghz;
    const auto observed = primary_scan_chanspec(wcl_primary_channel(bss.chanspec), band);
    bool channel_match = false;
    for (unsigned index = 0; index < delivery.target.channel_count && !channel_match; ++index)
        channel_match = delivery.target.channels[index] == observed;
    if (!channel_match) return false;
    if (!request.ssid_count) return true;
    for (unsigned index = 0; index < request.ssid_count; ++index) {
        ByteView ssid{};
        if (request.ssid_at(index, ssid) && (!ssid.count ||
            (ssid.count == bss.ssid.count && same_bytes(ssid.bytes, bss.ssid.bytes, ssid.count)))) return true;
    }
    return false;
}

void flush_pending_eapol(NativeStation &station) noexcept {
    auto &p = station.pending_eapol;
    if (!p.active) return;
    const auto tx = station.radio.send_data({p.frame, p.frame_len});
    if (tx == ControlLink::Tx::Blocked && ++p.attempts < 100u) return;

    if (p.action == Wpa2Supplicant::Action::SendM2) {
        klog("[pectin:wifi] native WPA2 M1->M2 tx=%u bytes=%zu attempts=%u\n",
             static_cast<unsigned>(tx), p.frame_len, p.attempts);
    } else if (p.action == Wpa2Supplicant::Action::InstallPtkGtkAndSendM4) {
        bool auth_ok = false;
        if (tx == ControlLink::Tx::Sent) {
            const bool ptk_ok = station.radio.set_ccmp_key(true, 0, p.tk, nullptr);
            const bool gtk_ok = !p.have_gtk ||
                station.radio.set_ccmp_key(false, p.gtk_index, p.gtk, p.rsc);
            auth_ok = ptk_ok && gtk_ok && station.radio.authorize();
            klog("[pectin:wifi] native WPA2 M3->M4 tx=%u ptk=%u gtk=%u(idx=%u) auth=%u\n",
                 static_cast<unsigned>(tx), ptk_ok, gtk_ok, p.gtk_index, auth_ok);
        }
    } else if (p.action == Wpa2Supplicant::Action::InstallGtkAndSendG2) {
        const bool gtk_ok = (tx == ControlLink::Tx::Sent) &&
            station.radio.set_ccmp_key(false, p.gtk_index, p.gtk, p.rsc);
        klog("[pectin:wifi] native WPA2 G1->G2 tx=%u gtk=%u(idx=%u)\n",
             static_cast<unsigned>(tx), gtk_ok, p.gtk_index);
    }
    erase_secret(&p, sizeof(p));
}

void send_reply(NativeStation &station, const Wpa2Supplicant::Result &res) noexcept {
    if (res.action == Wpa2Supplicant::Action::SendM2 ||
        res.action == Wpa2Supplicant::Action::InstallPtkGtkAndSendM4 ||
        res.action == Wpa2Supplicant::Action::InstallGtkAndSendG2) {
        auto &p = station.pending_eapol;
        erase_secret(&p, sizeof(p));
        if (res.reply_len <= sizeof(p.frame)) {
            p.active = true;
            mem_copy(p.frame, res.reply, res.reply_len);
            p.frame_len = res.reply_len;
            p.action = res.action;
            mem_copy(p.tk, res.tk, sizeof(p.tk));
            mem_copy(p.gtk, res.gtk, sizeof(p.gtk));
            mem_copy(p.rsc, res.rsc, sizeof(p.rsc));
            p.gtk_index = res.gtk_index;
            p.have_gtk = res.have_gtk;
            p.attempts = 0;
            flush_pending_eapol(station);
        }
    } else if (res.action == Wpa2Supplicant::Action::MicMismatch) {
        klog("[pectin:wifi] native WPA2 EAPOL MIC mismatch (wrong password?)\n");
    }
}

// The router drops message 2 unless it repeats the RSN element of the association request bit for bit. In the
// first request after the firmware starts, the firmware sets its own capabilities, so read back what it sent.
void confirm_assoc_rsn(NativeStation &station) noexcept {
    uint8_t rsn[kRsnIeMax], rsnxe[kRsnxeMax];
    unsigned rsnxe_bytes = 0;
    const unsigned rsn_bytes = station.radio.association_rsn(rsn, rsnxe, rsnxe_bytes);
    if (!rsn_bytes) {
        klog("[pectin:wifi] native WPA2 association RSNE unavailable\n");
        return;
    }
    Wpa2Supplicant::Result res{};
    station.wpa2.set_assoc_rsn({rsn, rsn_bytes}, res);
    send_reply(station, res);
    erase_secret(&res, sizeof(res));
}

void receive_frame(void *context, ByteView frame) noexcept {
    auto &station = *static_cast<NativeStation *>(context);
    auto &endpoint = station.endpoint;
    const auto st = station.radio.station();
    const bool is_eapol = eapol_frame(frame);
    if (is_eapol && station.wpa2.armed()) {
        Wpa2Supplicant::Result res{};
        station.wpa2.process_eapol(frame, pectin::aes::aes128_decrypt_block, res);
        send_reply(station, res);
        erase_secret(&res, sizeof(res));
        return;
    }
    if ((st == ControlLink::Station::Connected ||
         (st == ControlLink::Station::Associated && is_eapol)) &&
        endpoint.pool && endpoint.rx) {
        const bool ok = receive_skywalk_frame(*endpoint.pool, *endpoint.rx, frame);
        if (ok) {
            ++station.rx_ok;
            endpoint.rx_packets = station.rx_ok;
        }
        if (is_eapol) klog("[pectin:wifi] native EAPOL RX bytes=%zu enqueued=%u\n", frame.count, ok);
    }
}

[[gnu::cold, clang::minsize]] void dispose(NativeStation *station) noexcept {
    station->wpa2.reset();
    erase_secret(&station->pending_eapol, sizeof(station->pending_eapol));
    erase_secret(station->last_join_request, sizeof(station->last_join_request));
    erase_secret(station->endpoint.cached_pmk, sizeof(station->endpoint.cached_pmk));
    erase_secret(station->endpoint.key_ring, sizeof(station->endpoint.key_ring));
    if (station->endpoint.lock) kpi_IOLockFree(station->endpoint.lock);
    station->~NativeStation();
    kpi_IOFreeData(station, sizeof(NativeStation));
}

bool is_broadcast_or_zero(const uint8_t *mac) noexcept {
    constexpr uint8_t ff[6]{0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    return same_bytes(mac, ff, 6) || same_bytes(mac, kAnyBssid, 6);
}

void service_cipher_keys(NativeStation &station) noexcept {
    auto &endpoint = station.endpoint;
    for (;;) {
        PendingCipherKey item{};
        bool have = false;
        kpi_IOLockLock(endpoint.lock);
        if (endpoint.key_head != endpoint.key_tail) {
            mem_copy(&item, &endpoint.key_ring[endpoint.key_head], sizeof(item));
            erase_secret(&endpoint.key_ring[endpoint.key_head], sizeof(PendingCipherKey));
            endpoint.key_head = (endpoint.key_head + 1u) % StationEndpoint::kKeyRingSize;
            have = true;
        }
        kpi_IOLockUnlock(endpoint.lock);
        if (!have) break;

        if (item.cipher_type == 6u || item.cipher_type == 9u) {
            kpi_IOLockLock(endpoint.lock);
            erase_secret(endpoint.cached_pmk, sizeof(endpoint.cached_pmk));
            if (item.key_len && item.key_len <= sizeof(endpoint.cached_pmk)) {
                mem_copy(endpoint.cached_pmk, item.key_data, item.key_len);
                endpoint.cached_pmk_len = item.key_len;
                endpoint.cached_pmk_passphrase = (item.cipher_type == 9u);
            } else {
                endpoint.cached_pmk_len = 0;
                endpoint.cached_pmk_passphrase = false;
            }
            kpi_IOLockUnlock(endpoint.lock);
            klog("[pectin:wifi] native PMK cached len=%u pass=%u\n", item.key_len, item.cipher_type == 9u);
        } else if (item.cipher_type == 0u) {
            (void)station.radio.clear_keys();
            klog("[pectin:wifi] native cipher keys cleared\n");
        } else if (item.cipher_type == 5u || item.cipher_type == 8u) {
            const bool pairwise = !is_broadcast_or_zero(item.key_ea) && item.key_index == 0u;
            const bool ok = station.radio.set_ccmp_key(pairwise, item.key_index,
                                                       item.key_len ? item.key_data : nullptr, nullptr);
            klog("[pectin:wifi] native key applied cipher=%u pairwise=%u idx=%u ok=%u\n",
                 item.cipher_type, pairwise, item.key_index, ok);
            if (ok && station.radio.authorize()) {
                kpi_IOLockLock(endpoint.lock);
                endpoint.connected = true;
                kpi_IOLockUnlock(endpoint.lock);
                klog("[pectin:wifi] native host RSN authorized -> Connected\n");
            }
        } else {
            klog("[pectin:wifi] native cipher=%u ignored\n", item.cipher_type);
        }
        erase_secret(&item, sizeof(item));
    }
}

void on_roam_started(void *context) noexcept {
    if (context) static_cast<NativeStation *>(context)->roam_pending = true;
}

void service_roam(NativeStation &station, ControlLink::Station &prev_state) noexcept {
    if (!station.roam_pending) return;
    station.roam_pending = false;
    auto &endpoint = station.endpoint;
    uint8_t pmk[32];
    uint8_t active_mac[6];
    uint8_t old_bssid[6];
    bool have_pmk = false;
    kpi_IOLockLock(endpoint.lock);
    if (endpoint.cached_pmk_len == sizeof(pmk)) {
        mem_copy(pmk, endpoint.cached_pmk, sizeof(pmk));
        have_pmk = true;
    }
    mem_copy(active_mac, endpoint.radio_address, sizeof(active_mac));
    mem_copy(old_bssid, endpoint.active_bss.bssid, sizeof(old_bssid));
    kpi_IOLockUnlock(endpoint.lock);

    StationBss new_bss{};
    uint8_t rsn[kRsnIeMax];
    unsigned rsn_len = 0;
    if (have_pmk && station.radio.confirm_wpa2_roam(new_bss, rsn, rsn_len)) {
        erase_secret(&station.pending_eapol, sizeof(station.pending_eapol));
        station.wpa2.reset();
        const bool armed = station.wpa2.arm(pmk, new_bss.bssid, active_mac, {rsn, rsn_len}, now_usec());
        erase_secret(pmk, sizeof(pmk));
        if (armed) {
            kpi_IOLockLock(endpoint.lock);
            mem_copy(&endpoint.active_bss, &new_bss, sizeof(new_bss));
            endpoint.connected = false;
            kpi_IOLockUnlock(endpoint.lock);
            prev_state = ControlLink::Station::Associated;
            klog("[pectin:wifi] native WPA2 roam re-armed for bssid=%012llx\n",
                 static_cast<unsigned long long>(mac_number(new_bss.bssid)));
            return;
        }
    }
    erase_secret(pmk, sizeof(pmk));
    station.wpa2.reset();
    erase_secret(&station.pending_eapol, sizeof(station.pending_eapol));
    (void)station.radio.disconnect();
    kpi_IOLockLock(endpoint.lock);
    endpoint.associated = false;
    endpoint.connected = false;
    endpoint.connect_complete_sent = false;
    endpoint.active_beacon_len = 0;
    endpoint.active_rsn_len = 0;
    kpi_IOLockUnlock(endpoint.lock);
    post_deauth(endpoint, 1, old_bssid, true);
    prev_state = ControlLink::Station::Idle;
}

void service_leave_and_abort(NativeStation &station, ControlLink::Station &prev_state, bool slept = false) noexcept {
    auto &endpoint = station.endpoint;
    kpi_IOLockLock(endpoint.lock);
    const bool leave = endpoint.leave_pending;
    const bool abort = endpoint.join_abort_pending;
    endpoint.leave_pending = false;
    endpoint.join_abort_pending = false;
    uint8_t bssid[6];
    mem_copy(bssid, endpoint.active_bss.bssid, 6);
    kpi_IOLockUnlock(endpoint.lock);
    if (!leave && !abort) return;

    const bool was_joining = (prev_state == ControlLink::Station::Joining);
    const bool was_up = (prev_state == ControlLink::Station::Associated ||
                         prev_state == ControlLink::Station::Connected);
    station.wpa2.reset();
    erase_secret(&station.pending_eapol, sizeof(station.pending_eapol));
    erase_secret(station.last_join_request, sizeof(station.last_join_request));
    station.have_last_join = false;
    station.join_retry_pending = false;
    station.join_retries = 0;
    (void)station.radio.disconnect();
    kpi_IOLockLock(endpoint.lock);
    endpoint.associated = false;
    endpoint.connected = false;
    endpoint.connect_complete_sent = false;
    endpoint.cached_rssi = 0;
    endpoint.cached_rate_mbps = 0;
    endpoint.cached_nrate = 0;
    endpoint.active_beacon_len = 0;
    endpoint.active_rsn_len = 0;
    mem_zero(&endpoint.active_bss, sizeof(endpoint.active_bss));
    kpi_IOLockUnlock(endpoint.lock);
    prev_state = ControlLink::Station::Idle;
    if ((abort || slept) && was_joining) post_assoc_failure(endpoint, 1, 1, bssid);
    // macOS didn't ask to leave, so it hears of a lost connection and joins again.
    else if (slept && was_up) post_deauth(endpoint, 1, bssid, true);
    else if (leave && was_up) post_link_status(endpoint, bssid, false, 0);
    klog("[pectin:wifi] native station disconnected (leave=%u abort=%u)\n", leave, abort);
}

void service_power(NativeStation &station) noexcept {
    auto &endpoint = station.endpoint;
    bool pending = false;
    bool target = true;
    kpi_IOLockLock(endpoint.lock);
    if (endpoint.power_pending) {
        pending = true;
        target = endpoint.power_target;
        endpoint.power_pending = false;
    }
    const bool in_use = endpoint.associated || endpoint.connected || endpoint.join_pending;
    const bool announce = endpoint.announce_pending && !in_use;
    endpoint.announce_pending = false;
    kpi_IOLockUnlock(endpoint.lock);
    bool ok = true;
    if (pending) {
        ok = station.radio.set_radio_power(target);
        klog("[pectin:wifi] native radio power=%u ok=%u\n", target, ok);
    }
    // When the interface attaches after airportd has started, airportd refuses to auto-join until it hears that
    // the driver is available. It missed the first message, so repeat it when macOS asks for the radio to be on.
    if (announce && target && ok) (void)publish_mac80211_availability(true);
}

void service_country(NativeStation &station) noexcept {
    auto &endpoint = station.endpoint;
    char cc[3]{};
    bool pending = false;
    kpi_IOLockLock(endpoint.lock);
    if (endpoint.country_pending && endpoint.radio_up) {
        mem_copy(cc, endpoint.pending_country, sizeof(cc));
        endpoint.country_pending = false;
        pending = true;
    }
    kpi_IOLockUnlock(endpoint.lock);
    if (!pending) return;
    const bool ok = station.radio.set_country(cc);
    klog("[pectin:wifi] country %s ok=%u\n", cc, ok);
    if (!ok) return;
    FirmwareScanChannels updated;
    mem_zero(&updated, sizeof(updated));
    read_firmware_channels(station.radio, updated);
    if (!updated.count) return;
    kpi_IOLockLock(endpoint.lock);
    mem_copy(&endpoint.channels, &updated, sizeof(updated));
    kpi_IOLockUnlock(endpoint.lock);
    post_stock_scan_event(&endpoint.wcl, kMessageCountryChanged, {});
}

void service_mac_address(NativeStation &station) noexcept {
    auto &endpoint = station.endpoint;
    uint8_t mac[6];
    bool pending = false;
    kpi_IOLockLock(endpoint.lock);
    if (endpoint.mac_pending) {
        mem_copy(mac, endpoint.pending_address, sizeof(mac));
        endpoint.mac_pending = false;
        pending = !same_bytes(mac, endpoint.radio_address, sizeof(mac));
    }
    kpi_IOLockUnlock(endpoint.lock);
    if (!pending) return;
    if (station.radio.set_cur_etheraddr(mac)) {
        kpi_IOLockLock(endpoint.lock);
        mem_copy(endpoint.radio_address, mac, sizeof(mac));
        kpi_IOLockUnlock(endpoint.lock);
    }
}

void service_join(NativeStation &station, ControlLink::Station &prev_state) noexcept {
    auto &endpoint = station.endpoint;
    uint8_t request[kWclAssociateBytes];
    uint8_t pmk[64];
    unsigned pmk_len = 0;
    bool pmk_pass = false;
    uint8_t old_bssid[6];
    bool was_up = false;
    bool pending = false;
    bool is_retry = false;
    kpi_IOLockLock(endpoint.lock);
    if (endpoint.join_pending) {
        pending = true;
        mem_copy(request, endpoint.join_request, sizeof(request));
        pmk_len = endpoint.cached_pmk_len;
        pmk_pass = endpoint.cached_pmk_passphrase;
        if (pmk_len) mem_copy(pmk, endpoint.cached_pmk, pmk_len);
        was_up = endpoint.associated || endpoint.connected;
        mem_copy(old_bssid, endpoint.active_bss.bssid, sizeof(old_bssid));
        endpoint.join_pending = false;
    } else if (station.join_retry_pending && station.have_last_join && endpoint.radio_up) {
        pending = true;
        is_retry = true;
        mem_copy(request, station.last_join_request, sizeof(request));
        pmk_len = endpoint.cached_pmk_len;
        pmk_pass = endpoint.cached_pmk_passphrase;
        if (pmk_len) mem_copy(pmk, endpoint.cached_pmk, pmk_len);
    }
    kpi_IOLockUnlock(endpoint.lock);
    if (!pending) return;

    station.join_retry_pending = false;
    if (!is_retry) {
        mem_copy(station.last_join_request, request, sizeof(request));
        station.have_last_join = true;
        station.join_retries = 0;
    }
    station.roam_pending = false;
    station.wpa2.reset();
    erase_secret(&station.pending_eapol, sizeof(station.pending_eapol));
    if (was_up) {
        kpi_IOLockLock(endpoint.lock);
        endpoint.associated = false;
        endpoint.connected = false;
        endpoint.connect_complete_sent = false;
        endpoint.active_beacon_len = 0;
        endpoint.active_rsn_len = 0;
        kpi_IOLockUnlock(endpoint.lock);
        post_link_status(endpoint, old_bssid, false, 0);
    }
    StationBss selected{};
    uint8_t beacon[kWclBeaconBytesMax];
    size_t beacon_len = 0;
    const bool submitted = begin_wcl_native_join(station.radio, {request, sizeof(request)},
                                                 pmk_len ? pmk : nullptr, pmk_len, pmk_pass, selected,
                                                 beacon, &beacon_len);
    if (submitted && station.radio.fw_supplicant() && pmk_len == 32u) {
        uint8_t active_mac[6];
        kpi_IOLockLock(endpoint.lock);
        mem_copy(active_mac, endpoint.radio_address, sizeof(active_mac));
        kpi_IOLockUnlock(endpoint.lock);
        (void)station.wpa2.arm(pmk, selected.bssid, active_mac, {}, now_usec());
    }
    erase_secret(pmk, sizeof(pmk));
    if (!submitted) {
        WclJoinRequest parsed{};
        WclJoinCandidate cand{};
        const uint8_t *fail_bssid = (read_wcl_join_request({request, sizeof(request)}, parsed) == JoinRequestResult::Valid &&
                                     parsed.candidate_at(0, cand)) ? cand.bssid : kAnyBssid;
        klog("[pectin:wifi] native WCL join submit failed\n");
        erase_secret(station.last_join_request, sizeof(station.last_join_request));
        station.have_last_join = false;
        station.join_retries = 0;
        post_assoc_failure(endpoint, 1, 1, fail_bssid);
        prev_state = ControlLink::Station::Idle;
        return;
    }

    const auto assoc_rsn = station.radio.last_assoc_rsn();
    int16_t live_noise = 0;
    const bool got_noise = station.radio.read_noise(live_noise);
    kpi_IOLockLock(endpoint.lock);
    if (got_noise) endpoint.cached_noise = live_noise;
    const int16_t noise = endpoint.cached_noise;
    mem_copy(&endpoint.active_bss, &selected, sizeof(selected));
    if (beacon_len && beacon_len <= sizeof(endpoint.active_beacon)) {
        mem_copy(endpoint.active_beacon, beacon, beacon_len);
        if (load_le16(endpoint.active_beacon + 0x34) == 0 && noise < 0 && noise >= -127) {
            store_le16(endpoint.active_beacon + 0x34, static_cast<uint16_t>(noise));
            if (selected.rssi < 0 && selected.rssi >= -127)
                store_le16(endpoint.active_beacon + 0x36,
                           static_cast<uint16_t>(selected.rssi > noise ? selected.rssi - noise : 0));
        }
        endpoint.active_beacon_len = beacon_len;
    } else {
        endpoint.active_beacon_len = 0;
    }
    if (assoc_rsn.bytes && assoc_rsn.count && assoc_rsn.count <= sizeof(endpoint.active_rsn)) {
        mem_copy(endpoint.active_rsn, assoc_rsn.bytes, assoc_rsn.count);
        endpoint.active_rsn_len = assoc_rsn.count;
    } else {
        endpoint.active_rsn_len = 0;
    }
    endpoint.associated = false;
    endpoint.connected = false;
    endpoint.connect_complete_sent = false;
    endpoint.cached_rssi = selected.rssi;
    endpoint.cached_rate_mbps = (selected.chanspec & 0xc000u) == 0xc000u ? 433u : 72u;
    endpoint.cached_nrate = 0;
    kpi_IOLockUnlock(endpoint.lock);
    prev_state = ControlLink::Station::Joining;
}

void service_station_state(NativeStation &station, ControlLink::Station &prev_state) noexcept {
    auto &endpoint = station.endpoint;
    const auto cur = station.radio.station();
    if (cur == prev_state) return;

    uint8_t bssid[6];
    mem_copy(bssid, station.radio.bssid(), 6);
    if (cur == ControlLink::Station::Associated) {
        if (station.wpa2.armed()) confirm_assoc_rsn(station);
        int16_t noise = 0;
        const bool got_noise = station.radio.read_noise(noise);
        const bool host_rsn = !station.radio.fw_supplicant();
        kpi_IOLockLock(endpoint.lock);
        if (got_noise) endpoint.cached_noise = noise;
        endpoint.associated = true;
        if (host_rsn) endpoint.connect_complete_sent = true;
        kpi_IOLockUnlock(endpoint.lock);
        klog("[pectin:wifi] native WCL posting assoc complete (bssid=%012llx host_rsn=%u)\n",
             static_cast<unsigned long long>(mac_number(bssid)), host_rsn);
        post_assoc_success(endpoint, bssid, host_rsn);
    } else if (cur == ControlLink::Station::Connected) {
        erase_secret(station.last_join_request, sizeof(station.last_join_request));
        station.have_last_join = false;
        station.join_retry_pending = false;
        station.join_retries = 0;
        int16_t rssi = 0, noise = 0;
        uint32_t rate = 0;
        const bool got_rssi = station.radio.read_rssi(rssi);
        const bool got_noise = station.radio.read_noise(noise);
        const bool got_rate = station.radio.read_rate(rate);
        // The router's channel can be wider than the one both sides agreed on.
        uint16_t chanspec = 0;
        uint32_t nrate = 0;
        const bool got_nrate = station.radio.read_nrate(nrate);
        const bool got_channel = station.radio.read_chanspec(chanspec) && wcl_primary_channel(chanspec);
        klog("[pectin:wifi] connected on channel %u (chanspec=%04x router=%04x rate=%u nrate=%08x country=%s)\n",
             wcl_primary_channel(chanspec), chanspec, endpoint.active_bss.chanspec, rate, nrate,
             endpoint.channels.country);
        kpi_IOLockLock(endpoint.lock);
        if (got_channel) endpoint.active_bss.chanspec = chanspec;
        const bool need_assoc = !endpoint.associated;
        const bool need_connect = !endpoint.connect_complete_sent;
        endpoint.associated = true;
        endpoint.connected = true;
        endpoint.connect_complete_sent = true;
        if (got_rssi) endpoint.cached_rssi = rssi;
        if (got_noise) endpoint.cached_noise = noise;
        if (got_rate) endpoint.cached_rate_mbps = rate;
        if (got_nrate) endpoint.cached_nrate = nrate;
        char country[3]{};
        if (endpoint.active_beacon_len > kWclBeaconHeaderBytes &&
            router_country({endpoint.active_beacon + kWclBeaconHeaderBytes,
                            endpoint.active_beacon_len - kWclBeaconHeaderBytes}, country) &&
            (country[0] != endpoint.channels.country[0] || country[1] != endpoint.channels.country[1])) {
            mem_copy(endpoint.pending_country, country, sizeof(country));
            endpoint.country_pending = true;
        }
        kpi_IOLockUnlock(endpoint.lock);
        if (need_assoc) {
            klog("[pectin:wifi] native WCL posting assoc+connect complete (bssid=%012llx)\n",
                 static_cast<unsigned long long>(mac_number(bssid)));
            post_assoc_success(endpoint, bssid, need_connect);
        } else if (need_connect) {
            klog("[pectin:wifi] native WCL posting connect complete (bssid=%012llx)\n",
                 static_cast<unsigned long long>(mac_number(bssid)));
            post_connect_complete(endpoint, bssid);
        }
    } else if (cur == ControlLink::Station::Failed) {
        const uint16_t reason = station.radio.last_disconnect_reason() ? station.radio.last_disconnect_reason() : 1u;
        const bool is_deauth = station.radio.last_disconnect_deauth();
        kpi_IOLockLock(endpoint.lock);
        const bool during_join = !endpoint.connect_complete_sent;
        const bool was_associated = endpoint.associated;
        // A router drops a client with a wrong password only after the association, and gives no clear reason.
        // Retry only before that point, so that macOS hears of a wrong password at once.
        const bool can_retry = during_join && !was_associated && station.have_last_join &&
                               station.join_retries < 2u && endpoint.radio_up &&
                               !endpoint.leave_pending && !endpoint.join_abort_pending && !endpoint.join_pending;
        endpoint.associated = false;
        endpoint.connected = false;
        endpoint.connect_complete_sent = false;
        endpoint.cached_rssi = 0;
        endpoint.cached_rate_mbps = 0;
        endpoint.cached_nrate = 0;
        endpoint.active_beacon_len = 0;
        endpoint.active_rsn_len = 0;
        kpi_IOLockUnlock(endpoint.lock);
        if (can_retry) {
            ++station.join_retries;
            klog("[pectin:wifi] native WCL association failed (reason=%u), retrying (%u/2)\n",
                 reason, station.join_retries);
            station.wpa2.reset();
            erase_secret(&station.pending_eapol, sizeof(station.pending_eapol));
            (void)station.radio.disconnect();
            kpi_IOSleep(100);
            station.join_retry_pending = true;
            prev_state = ControlLink::Station::Idle;
            return;
        }
        erase_secret(station.last_join_request, sizeof(station.last_join_request));
        station.have_last_join = false;
        station.join_retries = 0;
        if (during_join && was_associated) {
            klog("[pectin:wifi] native WCL handshake failed reason=%u bssid=%012llx\n",
                 reason, static_cast<unsigned long long>(mac_number(bssid)));
            uint8_t connect[kConnectCompleteBytes];
            write_connect_complete_event(connect, 1, reason, bssid);
            post_stock_scan_event(&endpoint.wcl, kMessageConnectComplete, {connect, sizeof(connect)});
            post_link_status(endpoint, bssid, false, reason);
        } else if (during_join) {
            klog("[pectin:wifi] native WCL join failed reason=%u bssid=%012llx\n",
                 reason, static_cast<unsigned long long>(mac_number(bssid)));
            post_assoc_failure(endpoint, 1, reason, bssid);
        } else {
            klog("[pectin:wifi] native WCL link lost reason=%u deauth=%u bssid=%012llx\n",
                 reason, is_deauth, static_cast<unsigned long long>(mac_number(bssid)));
            post_deauth(endpoint, reason, bssid, is_deauth);
        }
        station.wpa2.reset();
        (void)station.radio.disconnect();
        prev_state = ControlLink::Station::Idle;
        return;
    }
    prev_state = cur;
}

ControlLink::TxRing service_tx_ring(NativeStation &station) noexcept {
    using TxRing = ControlLink::TxRing;
    auto &endpoint = station.endpoint;
    if (!endpoint.tx) return TxRing::Idle;
    // Without a connection, sending drops the packets, whatever the flow control says.
    const auto blocked = [&](AccessCategory category) {
        return station.radio.station() == ControlLink::Station::Connected && station.radio.blocked(category);
    };
    bool more = false;
    for (unsigned n = 0; n < 64; ++n) {
        auto category = AccessCategory::BestEffort;
        kpi_IOLockLock(endpoint.lock);
        auto *packet = endpoint.tx_rings.next(blocked, category);
        more = endpoint.tx_rings.waiting();
        kpi_IOLockUnlock(endpoint.lock);
        if (!packet) return more ? TxRing::Retry : TxRing::Idle;
        const auto tx = transmit_skywalk_packet(station.radio, *endpoint.tx, *packet, category);
        if (tx == PacketTransmission::Retry) return TxRing::Retry;
        if (tx == PacketTransmission::Sent) {
            ++station.tx_ok;
            endpoint.tx_packets = station.tx_ok;
        }
        kpi_IOLockLock(endpoint.lock);
        endpoint.tx_rings[category].pop();
        more = endpoint.tx_rings.waiting();
        kpi_IOLockUnlock(endpoint.lock);
    }
    return more ? TxRing::More : TxRing::Idle;
}

void service_link_quality(NativeStation &station, int16_t rssi, uint64_t now) noexcept {
    constexpr uint64_t interval_us = 5000000;
    if (now - station.reported_us < interval_us || !station.radio.confirms_peer()) return;
    auto &endpoint = station.endpoint;
    kpi_IOLockLock(endpoint.lock);
    const int16_t noise = endpoint.cached_noise;
    kpi_IOLockUnlock(endpoint.lock);
    post_link_quality(endpoint, {rssi, noise, static_cast<uint32_t>(station.tx_ok - station.reported_tx),
                                 static_cast<uint32_t>(station.rx_ok - station.reported_rx)});
    station.reported_us = now;
    station.reported_tx = station.tx_ok;
    station.reported_rx = station.rx_ok;
}

bool start_firmware(NativeStation &station) noexcept {
    auto &endpoint = station.endpoint;
    WlanCores cores{};
    if (!station.identify(station.host, station.bus, cores, true)) return false;
    station.host.begin_firmware_probe();
    if (!start_radio(station.host, station.bus, cores, station.firmware, station.descriptor, station.radio,
                     endpoint.address) ||
        !station.radio.prepare_station(receive_frame, nullptr, on_roam_started, &station)) return false;
    station.radio.send_during_scans([](void *context) noexcept {
        return service_tx_ring(*static_cast<NativeStation *>(context));
    });
    FirmwareScanChannels channels;
    mem_zero(&channels, sizeof(channels));
    read_firmware_channels(station.radio, channels);
    kpi_IOLockLock(endpoint.lock);
    mem_copy(endpoint.radio_address, endpoint.address, sizeof(endpoint.radio_address));
    mem_copy(&endpoint.channels, &channels, sizeof(channels));
    kpi_IOLockUnlock(endpoint.lock);
    return true;
}

// The firmware halted, the bus stopped answering or the chip was off. Tells macOS that the connection is gone, starts the
// firmware again with the settings macOS chose, and reports the driver as available, so that macOS can rejoin.
bool restart_firmware(NativeStation &station, bool irq_ok, ControlLink::Station &prev_state) noexcept {
    auto &endpoint = station.endpoint;
    stop_mac80211_requests(endpoint);
    kpi_IOLockLock(endpoint.lock);
    const bool joining = prev_state == ControlLink::Station::Joining ||
                         (endpoint.associated && !endpoint.connect_complete_sent);
    const bool was_up = endpoint.connect_complete_sent;
    uint8_t bssid[6], address[6];
    mem_copy(bssid, endpoint.active_bss.bssid, sizeof(bssid));
    mem_copy(address, endpoint.radio_address, sizeof(address));
    char country[3];
    mem_copy(country, endpoint.channels.country, sizeof(country));
    endpoint.join_pending = false;
    endpoint.leave_pending = false;
    endpoint.join_abort_pending = false;
    endpoint.associated = false;
    endpoint.connected = false;
    endpoint.connect_complete_sent = false;
    endpoint.cached_rssi = 0;
    endpoint.cached_rate_mbps = 0;
    endpoint.cached_nrate = 0;
    endpoint.active_beacon_len = 0;
    endpoint.active_rsn_len = 0;
    mem_zero(&endpoint.active_bss, sizeof(endpoint.active_bss));
    erase_secret(endpoint.key_ring, sizeof(endpoint.key_ring));
    endpoint.key_head = endpoint.key_tail = 0;
    kpi_IOLockUnlock(endpoint.lock);
    station.wpa2.reset();
    erase_secret(&station.pending_eapol, sizeof(station.pending_eapol));
    erase_secret(station.last_join_request, sizeof(station.last_join_request));
    station.have_last_join = false;
    station.join_retry_pending = false;
    station.join_retries = 0;
    station.roam_pending = false;
    prev_state = ControlLink::Station::Idle;
    if (was_up) post_deauth(endpoint, 1, bssid, true);
    else if (joining) post_assoc_failure(endpoint, 1, 1, bssid);
    (void)publish_mac80211_availability(false);

    station.irq.pause();
    station.radio.~ControlLink();
    station.bus.~Backplane();
    new (&station.bus) Backplane(station.host);
    new (&station.radio) ControlLink(station.bus);
    if (!station.host.restart() || !start_firmware(station) || (irq_ok && !station.irq.resume())) return false;

    kpi_IOLockLock(endpoint.lock);
    if (!endpoint.mac_pending && !same_bytes(address, endpoint.radio_address, sizeof(address))) {
        mem_copy(endpoint.pending_address, address, sizeof(address));
        endpoint.mac_pending = true;
    }
    if (!endpoint.country_pending && !same_bytes(reinterpret_cast<const uint8_t *>(country),
                                                reinterpret_cast<const uint8_t *>(endpoint.channels.country), 2)) {
        mem_copy(endpoint.pending_country, country, sizeof(country));
        endpoint.country_pending = true;
    }
    // The firmware starts with the radio on.
    endpoint.power_target = endpoint.radio_up;
    endpoint.power_pending = !endpoint.radio_up;
    endpoint.accepting = true;
    kpi_IOLockUnlock(endpoint.lock);
    (void)publish_mac80211_availability(true);
    klog("[pectin:wifi] native firmware restarted\n");
    return true;
}

enum class Slept : uint8_t { no, yes, without_firmware };

// Parks the worker with the radio off until the board wakes. The firmware stays loaded, except in a deep sleep.
// macOS hears of the lost connection only afterwards, because parts of its Wi-Fi stack may have stopped already.
Slept service_sleep(NativeStation &station, ControlLink::Station &prev_state) noexcept {
    auto &endpoint = station.endpoint;
    kpi_IOLockLock(endpoint.lock);
    const bool requested = station.sleep_requested;
    const bool turn_off = station.loses_firmware;
    const bool radio_up = endpoint.radio_up;
    kpi_IOLockUnlock(endpoint.lock);
    if (!requested) return Slept::no;
    if (radio_up) {
        (void)station.radio.disconnect();
        const bool ok = station.radio.set_radio_power(false);
        klog("[pectin:wifi] radio off for sleep ok=%u\n", ok);
    }
    if (turn_off) {
        station.irq.pause();
        station.host.turn_off();
    }
    kpi_IOLockLock(endpoint.lock);
    station.asleep = true;
    kpi_IOLockWakeup(endpoint.lock, &station.asleep, false);
    while (station.sleep_requested) kpi_IOLockSleep(endpoint.lock, &station.sleep_requested, kThreadUnint);
    station.asleep = false;
    if (turn_off) {
        kpi_IOLockUnlock(endpoint.lock);
        return Slept::without_firmware;
    }
    if (radio_up) {
        endpoint.leave_pending = true;
        endpoint.power_target = endpoint.radio_up;
        endpoint.power_pending = true;
        endpoint.announce_pending = endpoint.radio_up;
    }
    kpi_IOLockUnlock(endpoint.lock);
    if (radio_up) service_leave_and_abort(station, prev_state, true);
    return Slept::yes;
}

// The worker is about to end, so nobody may wait for it any more.
void retire(NativeStation &station) noexcept {
    kpi_IOLockLock(station.endpoint.lock);
    station.endpoint.radio_up = false;
    __atomic_store_n(&running_station, nullptr, __ATOMIC_RELEASE);
    kpi_IOLockWakeup(station.endpoint.lock, &station.asleep, false);
    kpi_IOLockUnlock(station.endpoint.lock);
}

void wake_native_station(void *context) noexcept {
    if (context) static_cast<sdio::Dat1Interrupt *>(context)->wake();
}

uint64_t make_deadline_ms(uint64_t ms) noexcept {
    uint64_t delta = 0;
    kpi_nanoseconds_to_absolutetime(ms * 1000000ULL, &delta);
    return kpi_mach_absolute_time() + delta;
}

void worker(void *context) noexcept {
    auto *station = static_cast<NativeStation *>(context);
    if (!start_mac80211_service(station->endpoint)) {
        dispose(station);
        kpi_IOExitThread();
        return;
    }
    const bool irq_ok = station->irq.start();
    if (irq_ok) {
        station->endpoint.wake_context = &station->irq;
        station->endpoint.wake_worker = wake_native_station;
    }
    auto prev_state = ControlLink::Station::Idle;
    uint64_t last_telemetry_us = 0;
    __atomic_store_n(&running_station, station, __ATOMIC_RELEASE);
    for (;;) {
        station->host.begin_firmware_probe();
        service_leave_and_abort(*station, prev_state);
        service_power(*station);
        const Slept slept = service_sleep(*station, prev_state);
        if (slept == Slept::yes) continue;
        if (slept == Slept::no) {
            service_mac_address(*station);
            service_cipher_keys(*station);
            service_join(*station, prev_state);
        }
        const uint64_t rx_before = station->rx_ok;
        const uint64_t tx_before = station->tx_ok;
        if (slept == Slept::without_firmware || !station->radio.service()) {
            if (slept == Slept::no) klog("[pectin:wifi] native firmware transport stopped, restarting\n");
            if (restart_firmware(*station, irq_ok, prev_state)) continue;
            retire(*station);
            klog("[pectin:wifi] native firmware restart failed, Wi-Fi stays off\n");
            break;
        }
        flush_pending_eapol(*station);
        service_roam(*station, prev_state);
        service_station_state(*station, prev_state);
        const auto tx_state = service_tx_ring(*station);
        const bool tx_busy = (tx_state != ControlLink::TxRing::Idle);
        const bool rx_more = station->radio.has_rx_pending();
        if (irq_ok && (station->rx_ok != rx_before || station->tx_ok != tx_before))
            station->irq.note_progress();
        const auto cur_st = station->radio.station();
        if (cur_st != ControlLink::Station::Joining && cur_st != ControlLink::Station::Associated &&
            !station->pending_eapol.active) {
            service_country(*station);
            service_mac80211_scan(station->endpoint, irq_ok ? &station->irq : nullptr);
        }

        const auto st = station->radio.station();
        if (st == ControlLink::Station::Connected) {
            const uint64_t now = now_usec();
            const uint64_t elapsed = now - last_telemetry_us;
            const bool active_data = tx_busy || rx_more;
            if (elapsed >= (active_data ? 15000000u : 5000000u)) {
                last_telemetry_us = now;
                int16_t rssi = 0, noise = 0;
                uint32_t rate = 0, nrate = 0;
                const bool got_rssi = station->radio.read_rssi(rssi);
                const bool got_noise = station->radio.read_noise(noise);
                const bool got_rate = station->radio.read_rate(rate);
                const bool got_nrate = station->radio.read_nrate(nrate);
                if (got_rssi || got_noise || got_rate || got_nrate) {
                    kpi_IOLockLock(station->endpoint.lock);
                    if (got_rssi) station->endpoint.cached_rssi = rssi;
                    if (got_noise) station->endpoint.cached_noise = noise;
                    if (got_rate) station->endpoint.cached_rate_mbps = rate;
                    if (got_nrate) station->endpoint.cached_nrate = nrate;
                    kpi_IOLockUnlock(station->endpoint.lock);
                }
                if (got_rssi) service_link_quality(*station, rssi, now);
            }
        } else {
            station->reported_us = now_usec();
            station->reported_tx = station->tx_ok;
            station->reported_rx = station->rx_ok;
        }
        if (irq_ok) {
            if (tx_state == ControlLink::TxRing::More || rx_more || station->join_retry_pending) continue;
            if (station->irq.rearm_after_drain()) {
                const uint64_t wait_ms = (tx_state == ControlLink::TxRing::Retry) ? 1u
                    : ((st == ControlLink::Station::Joining || st == ControlLink::Station::Associated) ? 50u
                       : (st == ControlLink::Station::Connected ? 1000u : 60000u));
                (void)station->irq.wait(make_deadline_ms(wait_ms));
                continue;
            }
        }
        const bool active = tx_busy || st == ControlLink::Station::Joining ||
                            st == ControlLink::Station::Associated || st == ControlLink::Station::Connected;
        kpi_IOSleep(active ? 1 : (station->endpoint.radio_up ? 10 : 20));
    }
    kpi_IOExitThread();
}

} // namespace

void set_asleep(bool asleep, bool deep) noexcept {
    auto *station = __atomic_load_n(&running_station, __ATOMIC_ACQUIRE);
    if (!station) return;
    auto &endpoint = station->endpoint;
    kpi_IOLockLock(endpoint.lock);
    station->sleep_requested = asleep;
    if (asleep) station->loses_firmware = deep;
    if (!asleep) kpi_IOLockWakeup(endpoint.lock, &station->sleep_requested, false);
    kpi_IOLockUnlock(endpoint.lock);
    if (!asleep) return;
    endpoint.wake();
    kpi_IOLockLock(endpoint.lock);
    while (!station->asleep && __atomic_load_n(&running_station, __ATOMIC_ACQUIRE))
        kpi_IOLockSleep(endpoint.lock, &station->asleep, kThreadUnint);
    kpi_IOLockUnlock(endpoint.lock);
}

void service_mac80211_scan(StationEndpoint &station, sdio::Dat1Interrupt *dat1) noexcept {
    kpi_IOLockLock(station.lock);
    const bool pending = station.scan_pending;
    if (pending) {
        station.scan_running = true;
        station.scan_pending = false;
    }
    kpi_IOLockUnlock(station.lock);
    if (!pending) return;

    ScanEvents events(post_stock_scan_event, &station.wcl, station.scan_event);
    WclScanRequest request{};
    uint16_t channels[kFirmwareScanChannelMax];
    ByteView ssids[kEscanMaxSsids];
    EscanTarget target{};
    if (read_wcl_scan_request({station.scan_request, sizeof(station.scan_request)}, request) &&
        build_scan_target(request, station.channels, target, channels, ssids)) {
        klog("[pectin:wifi] native WCL scan requested type=%u private=%u active=%u channels=%u ssids=%u\n",
             request.scan_type, request.private_address, target.active, target.channel_count, target.ssid_count);
        int16_t live_noise = 0;
        if (station.radio->read_noise(live_noise)) {
            kpi_IOLockLock(station.lock);
            station.cached_noise = live_noise;
            kpi_IOLockUnlock(station.lock);
        }
        kpi_IOLockLock(station.lock);
        const int16_t fallback_noise = station.cached_noise;
        kpi_IOLockUnlock(station.lock);
        ScanDelivery delivery{events, request, target, fallback_noise, 0, 0};
        const auto report = [](void *context, const ScanBss &bss) {
            auto &state = *static_cast<ScanDelivery *>(context);
            ++state.seen;
            if (matches_scan(state, bss)) {
                ++state.reported;
                if (bss.phy_noise == 0 && state.fallback_noise < 0 && state.fallback_noise >= -127) {
                    ScanBss copy = bss;
                    copy.phy_noise = state.fallback_noise;
                    copy.snr = static_cast<int16_t>(copy.rssi > copy.phy_noise ? copy.rssi - copy.phy_noise : 0);
                    state.events.report(copy);
                } else {
                    state.events.report(bss);
                }
            }
        };
        ControlLink::ScanCompletion completion{};
        const bool ok = station.radio->scan(dat1, report, &delivery, &completion, &target);
        if (station.radio->read_noise(live_noise)) {
            kpi_IOLockLock(station.lock);
            station.cached_noise = live_noise;
            kpi_IOLockUnlock(station.lock);
        }
        const auto status = ok ? 0u : (completion.received && completion.firmware_status
            ? wcl_scan_status(completion.firmware_status) : static_cast<uint32_t>(kIOReturnError));
        events.complete(status);
        klog("[pectin:wifi] native WCL scan complete status=0x%x seen=%u reported=%u\n",
             status, delivery.seen, delivery.reported);
    } else {
        klog("[pectin:wifi] native WCL scan has no eligible channels (requested=%u active=%u)\n",
             request.channel_count, request.scan_type == 1);
        events.complete(static_cast<uint32_t>(kIOReturnBadArgument));
    }
    kpi_IOLockLock(station.lock);
    station.scan_running = false;
    kpi_IOLockUnlock(station.lock);
}

void stop_mac80211_requests(StationEndpoint &station) noexcept {
    kpi_IOLockLock(station.lock);
    station.accepting = false;
    const bool queued = station.scan_pending;
    station.scan_pending = false;
    kpi_IOLockUnlock(station.lock);
    if (queued) {
        ScanEvents events(post_stock_scan_event, &station.wcl, station.scan_event);
        events.complete(static_cast<uint32_t>(kIOReturnOffline));
    }
}

bool start_native_station(bool is_d0, const MmioRegion &firmware,
                          const FirmwareDescriptor &descriptor,
                          IdentifyChip identify) noexcept {
    void *memory = kpi_IOMallocData(sizeof(NativeStation));
    if (!memory) return false;
    auto *station = new (memory) NativeStation;
    mem_zero(&station->endpoint, sizeof(station->endpoint));
    station->endpoint.radio = &station->radio;
    station->endpoint.lock = kpi_IOLockAlloc();
    station->firmware = firmware;
    station->descriptor = descriptor;
    station->identify = identify;
    if (station->endpoint.lock && station->host.initialize(is_d0) && start_firmware(*station)) {
        int16_t noise = 0;
        if (station->radio.read_noise(noise)) station->endpoint.cached_noise = noise;
        station->endpoint.radio_up = true;
        if (kpi_IOCreateThread(worker, station)) return true;
    }
    dispose(station);
    return false;
}

} // namespace pectin::wifi::native
