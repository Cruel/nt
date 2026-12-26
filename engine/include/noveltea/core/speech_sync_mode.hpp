#pragma once
#ifndef NOVELTEA_CORE_SPEECH_SYNC_MODE_HPP
#define NOVELTEA_CORE_SPEECH_SYNC_MODE_HPP

namespace noveltea::core {

enum class SpeechSyncMode {
    Auto,
    Voice,
    Text,
    Always
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_SPEECH_SYNC_MODE_HPP
