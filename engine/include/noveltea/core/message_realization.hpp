#pragma once
#ifndef NOVELTEA_CORE_MESSAGE_REALIZATION_HPP
#define NOVELTEA_CORE_MESSAGE_REALIZATION_HPP

#include "noveltea/core/compiled_project.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace noveltea::core {

[[nodiscard]] std::optional<MessageId> system_message_id(std::string_view key) noexcept;
[[nodiscard]] std::optional<std::string_view> system_message_key(MessageId id) noexcept;

using MessageArgumentValue = std::variant<std::string, double, std::int64_t, bool>;

struct MessageArgument {
    std::string name;
    MessageArgumentValue value;
    bool operator==(const MessageArgument&) const = default;
};

struct CapturedMessageOccurrence {
    MessageId message_id = 0;
    std::vector<MessageArgument> arguments;
    bool operator==(const CapturedMessageOccurrence&) const = default;
};

struct MessageRealizationRequest {
    MessageRealizationRequest(MessageId message_id, std::string_view locale,
                              std::vector<MessageArgument> arguments = {},
                              TextMarkup markup = TextMarkup::Plain)
        : message_id(message_id), locale(locale), arguments(std::move(arguments)), markup(markup)
    {
    }

    MessageId message_id = 0;
    std::string_view locale;
    std::vector<MessageArgument> arguments;
    TextMarkup markup = TextMarkup::Plain;
};

struct RealizedMessage {
    std::string text;
    std::string_view locale;
};

// Stands in for one realized argument. A noncharacter never joins the grapheme before it.
inline constexpr std::string_view kMessageArgumentAtom = "\xef\xb7\x90";

class MessageRealizer {
public:
    explicit MessageRealizer(const compiled::Localization& localization) noexcept
        : m_localization(localization)
    {
    }

    [[nodiscard]] const std::vector<compiled::MessageArgumentDefinition>*
    argument_definitions(MessageId message_id) const noexcept;

    [[nodiscard]] const compiled::LocalizationEntry*
    resolved_entry(MessageId message_id, std::string_view locale) const noexcept;

    [[nodiscard]] std::optional<RealizedMessage>
    realize(const MessageRealizationRequest& request) const;

    // Selects the same text as `realize`, but emits one atom per placeholder and returns the
    // unescaped argument values in placeholder order.
    [[nodiscard]] std::optional<RealizedMessage>
    realize_with_argument_atoms(const MessageRealizationRequest& request,
                                std::vector<std::string>& atoms) const;

private:
    [[nodiscard]] std::optional<RealizedMessage> realize(const MessageRealizationRequest& request,
                                                         std::vector<std::string>* atoms) const;
    const compiled::Localization& m_localization;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_MESSAGE_REALIZATION_HPP
