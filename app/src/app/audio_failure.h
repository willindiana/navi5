/* Navi5 — what a playback failure means: this song, the connection or the console.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "app/audio_player.h"

namespace app {

enum class AudioFailure { none, unplayable, missing, network, tls, server, auth, output, unknown };

inline AudioFailure audio_failure(const AudioStatus &status)
{
    if (status.state != AudioState::error) return AudioFailure::none;
    switch (status.error_code) {
    case AudioError::demux: case AudioError::decode: return AudioFailure::unplayable;
    case AudioError::missing: return AudioFailure::missing;
    case AudioError::auth: return AudioFailure::auth;
    case AudioError::server: return AudioFailure::server;
    case AudioError::output: return AudioFailure::output;
    case AudioError::transport:
        if (status.http_status == 404) return AudioFailure::missing;
        if (status.http_status >= 300) return AudioFailure::server;
        // curl: TLS connect error, peer verification, CA file.
        if (status.curl_result == 35 || status.curl_result == 60 || status.curl_result == 77) return AudioFailure::tls;
        return AudioFailure::network; // Also a 200 or 206 that broke off on the way.
    default: return AudioFailure::unknown;
    }
}

/* Only these say nothing about the next song, so only these are skipped. */
inline bool song_failure(const AudioStatus &status)
{
    const auto failure = audio_failure(status);
    return failure == AudioFailure::unplayable || failure == AudioFailure::missing;
}

/* Source key; translate at use time. */
inline const char *audio_failure_key(const AudioStatus &status)
{
    switch (audio_failure(status)) {
    case AudioFailure::unplayable: return "Denne sangen kan ikke spilles av.";
    case AudioFailure::missing: return "Serveren fant ikke denne sangen.";
    case AudioFailure::network: return "Ingen kontakt med serveren. Kontroller nettverket.";
    case AudioFailure::tls: return status.curl_result == 77 ? "HTTPS CA-fil mangler eller er ugyldig. Installer gyldig CA-fil." :
        status.curl_result == 60 ? "HTTPS-sertifikat ikke godkjent. Kontroller navn, tillit og konsollklokke." :
        "TLS-forhandling feilet. Kontroller HTTPS-støtte og port.";
    case AudioFailure::server: return "Serveren svarte med en feil. Prøv igjen senere.";
    case AudioFailure::auth: return "Serveren avviste tilgangen. Logg inn på nytt.";
    case AudioFailure::output: return "Lydutgangen på konsollen sviktet. Prøv igjen.";
    default: return "Kunne ikke starte avspilling";
    }
}

} // namespace app
