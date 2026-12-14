#include "tilefinch/psp_network.h"
#include "site_preferences.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

TilefinchTlsGuidance tilefinch_tls_verification_guidance(
    uint32_t flags, bool flags_available, PspTimeStatus clock_status)
{
    if (clock_status != PSP_TIME_OK) {
        return TILEFINCH_TLS_GUIDANCE_TIME;
    }
    if (!flags_available) return TILEFINCH_TLS_GUIDANCE_DETAILS;
    if ((flags & (TILEFINCH_TLS_VERIFY_EXPIRED
                  | TILEFINCH_TLS_VERIFY_FUTURE)) != 0)
        return TILEFINCH_TLS_GUIDANCE_TIME;
    if ((flags & TILEFINCH_TLS_VERIFY_HOSTNAME) != 0)
        return TILEFINCH_TLS_GUIDANCE_REDIRECTED;
    if ((flags & TILEFINCH_TLS_VERIFY_NOT_TRUSTED) != 0)
        return TILEFINCH_TLS_GUIDANCE_UNTRUSTED;
    if ((flags & (TILEFINCH_TLS_VERIFY_BAD_MD
                  | TILEFINCH_TLS_VERIFY_BAD_PK
                  | TILEFINCH_TLS_VERIFY_BAD_KEY)) != 0) {
        return TILEFINCH_TLS_GUIDANCE_UNSUPPORTED;
    }
    return TILEFINCH_TLS_GUIDANCE_DETAILS;
}

const char *tilefinch_tls_verification_summary(
    const char *detail, uint32_t flags, bool flags_available,
    PspTimeStatus clock_status, TilefinchTlsGuidance *guidance)
{
    TilefinchTlsGuidance recovery = tilefinch_tls_verification_guidance(
        flags, flags_available, clock_status);
    /* Some transport versions provide the certificate error sentence but no
       verification flags. Recognize date failures without guessing from an
       unrelated timeout, and never change the verification decision. */
    bool future = flags_available
        && (flags & TILEFINCH_TLS_VERIFY_FUTURE) != 0;
    if ((!flags_available || flags == 0)
        && tilefinch_error_is_future_certificate(detail)) {
        future = true;
        recovery = TILEFINCH_TLS_GUIDANCE_TIME;
    }
    if (guidance != NULL) *guidance = recovery;
    if (clock_status != PSP_TIME_OK) return "PSP clock unavailable";
    if (future) return "Certificate not yet valid";
#ifdef TILEFINCH_APP_PROVIDER
    if (detail && strstr(detail, provider_fetch_error)) return provider_fetch_error;
#else
    (void)detail;
#endif
    return "Secure page fetch failed";
}

static bool enabled;
void psp_network_diagnostics_enable(bool value) { enabled = value; }
bool psp_network_diagnostics_enabled(void) { return enabled; }

void psp_network_diagnostics_record(PspNetwork *network)
{
    if (network == NULL || !network->diagnostics_enabled) return;
    unsigned count = network->diagnostic_count;
    if (count != 0 && count <= PSP_NETWORK_DIAGNOSTIC_EVENTS) {
        const PspNetworkDiagnosticEvent *last = &network->diagnostic_events[count - 1u];
        if (last->phase == network->status && last->apctl_state == network->apctl_state
            && last->native_result == network->native_result) return;
    }
    if (count >= PSP_NETWORK_DIAGNOSTIC_EVENTS) {
        if (network->diagnostic_dropped != UINT32_MAX) network->diagnostic_dropped++;
        return;
    }
    network->diagnostic_events[count] = (PspNetworkDiagnosticEvent) {
        network->elapsed_us, network->status, network->apctl_state,
        network->native_result
    };
    network->diagnostic_count++;
}

static bool append(char *output, size_t capacity, size_t *used,
                   const char *format, ...)
{
    if (*used >= capacity) return false;
    va_list args;
    va_start(args, format);
    int count = vsnprintf(output + *used, capacity - *used, format, args);
    va_end(args);
    if (count < 0 || (size_t) count >= capacity - *used) return false;
    *used += (size_t) count;
    return true;
}

bool psp_network_diagnostics_format(const PspNetwork *network,
                                   char *output, size_t capacity)
{
    if (output == NULL || capacity == 0) return false;
    output[0] = '\0';
    if (network == NULL || !network->diagnostics_enabled
        || network->diagnostic_count > PSP_NETWORK_DIAGNOSTIC_EVENTS) return false;
    size_t used = 0;
    bool okay = append(output, capacity, &used,
        "tilefinch-wifi-v1\nstatus=%d failed-phase=%d native=0x%08x\n"
        "profile=%d/%d fallback=%d security=%u static-ip=%d manual-dns=%d proxy=%d\n"
        "wlan-switch=%d power=%d apctl=%d\n"
        "profile-query-ok=0x%08x failed=0x%08x adopted=0x%08x\n"
        "elapsed-us=%llu attempts=%u resets=%u pumps=%zu max-pump-us=%llu\n"
        "free-start=%zu minimum=%zu ready=%zu block-start=%zu minimum=%zu ready=%zu\n"
        "events=%u dropped=%u\n",
        (int) network->status, (int) network->failure_phase, (unsigned) network->native_result,
        network->requested_profile_index, network->profile_index,
        network->profile_fallback_used, network->profile_security_type,
        network->profile_static_ip, network->profile_manual_dns, network->profile_uses_proxy,
        network->wlan_switch_state, network->wlan_power_state, network->apctl_state,
        (unsigned) network->profile_query_success_mask,
        (unsigned) network->profile_query_failure_mask,
        (unsigned) network->initialization_adopted_mask,
        (unsigned long long) network->elapsed_us, network->join_attempts,
        network->join_resets, network->pump_calls,
        (unsigned long long) network->maximum_pump_us,
        network->free_memory_start, network->free_memory_minimum, network->free_memory_ready,
        network->maximum_free_block_start, network->maximum_free_block_minimum,
        network->maximum_free_block_ready, network->diagnostic_count, network->diagnostic_dropped);
    for (unsigned at = 0; okay && at < PSP_NETWORK_STATUS_COUNT; at++) {
        if (network->phase_pump_calls[at] == 0) continue;
        okay = append(output, capacity, &used, "phase=%u calls=%zu pump-us=%llu\n",
            at, network->phase_pump_calls[at],
            (unsigned long long) network->phase_pump_us[at]);
    }
    for (unsigned at = 0; okay && at < network->diagnostic_count; at++) {
        const PspNetworkDiagnosticEvent *event = &network->diagnostic_events[at];
        okay = append(output, capacity, &used, "event=%llu phase=%d apctl=%d native=0x%08x\n",
            (unsigned long long) event->elapsed_us, (int) event->phase,
            event->apctl_state, (unsigned) event->native_result);
    }
    if (!okay) output[0] = '\0'; /* Never export a silently truncated report. */
    return okay;
}
