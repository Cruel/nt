#pragma once
#ifndef NOVELTEA_CORE_TYPED_SAVE_SLOT_ID_HPP
#define NOVELTEA_CORE_TYPED_SAVE_SLOT_ID_HPP

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace noveltea::core {

class TypedSaveSlotId {
public:
    enum class Kind : std::uint8_t {
        Manual,
        Autosave,
        Quicksave
    };

    [[nodiscard]] static TypedSaveSlotId manual(std::uint32_t number) noexcept
    {
        return TypedSaveSlotId(Kind::Manual, number);
    }
    [[nodiscard]] static TypedSaveSlotId autosave() noexcept
    {
        return TypedSaveSlotId(Kind::Autosave, 0);
    }
    [[nodiscard]] static TypedSaveSlotId quicksave() noexcept
    {
        return TypedSaveSlotId(Kind::Quicksave, 0);
    }
    [[nodiscard]] Kind kind() const noexcept { return m_kind; }
    [[nodiscard]] std::uint32_t number() const noexcept { return m_number; }
    [[nodiscard]] bool is_manual() const noexcept { return m_kind == Kind::Manual; }
    [[nodiscard]] bool is_autosave() const noexcept { return m_kind == Kind::Autosave; }
    [[nodiscard]] bool is_quicksave() const noexcept { return m_kind == Kind::Quicksave; }
    [[nodiscard]] constexpr std::string_view kind_name() const noexcept
    {
        switch (m_kind) {
        case Kind::Manual:
            return "manual";
        case Kind::Autosave:
            return "autosave";
        case Kind::Quicksave:
            return "quicksave";
        }
        return "manual";
    }
    [[nodiscard]] std::string display_label() const
    {
        switch (m_kind) {
        case Kind::Autosave:
            return "Autosave";
        case Kind::Quicksave:
            return "Quicksave";
        case Kind::Manual:
            return "Slot " + std::to_string(m_number);
        }
        return "Slot " + std::to_string(m_number);
    }
    auto operator<=>(const TypedSaveSlotId&) const = default;

private:
    TypedSaveSlotId(Kind kind, std::uint32_t number) noexcept : m_kind(kind), m_number(number) {}
    Kind m_kind;
    std::uint32_t m_number;
};

struct TypedSaveSlotIdHash {
    [[nodiscard]] std::size_t operator()(const TypedSaveSlotId& slot) const noexcept;
};

} // namespace noveltea::core

#endif // NOVELTEA_CORE_TYPED_SAVE_SLOT_ID_HPP
