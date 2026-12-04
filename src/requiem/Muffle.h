// The game's sound, muffled while Instinct is on: quieter, and its highs cut, as through a
// wall.
//
// The game plays through DirectSound, which Windows mixes itself into a WASAPI stream of the
// game's own process. Requiem filters that mix where it is handed to Windows
// (IAudioRenderClient::ReleaseBuffer): a low-pass and a lower volume, both following
// Instinct's fade. Only the stream DirectSound opened is touched: Instinct's own sound, played
// through waveOut, stays clear.
#pragma once

namespace Muffle
{
    bool Install();
}
