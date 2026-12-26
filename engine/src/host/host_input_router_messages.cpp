#include "host/host_input_router.hpp"

#include "noveltea/core/runtime_messages.hpp"
#include "noveltea/core/runtime_shell_contracts.hpp"

#include <utility>

namespace noveltea::host {

HostRuntimeInputSlot::HostRuntimeInputSlot() noexcept = default;
HostRuntimeInputSlot::HostRuntimeInputSlot(std::nullopt_t) noexcept {}
HostRuntimeInputSlot::HostRuntimeInputSlot(core::RuntimeInputMessage input)
    : m_value(std::make_unique<core::RuntimeInputMessage>(std::move(input)))
{
}
HostRuntimeInputSlot::~HostRuntimeInputSlot() = default;
HostRuntimeInputSlot::HostRuntimeInputSlot(const HostRuntimeInputSlot& other)
    : m_value(other.m_value ? std::make_unique<core::RuntimeInputMessage>(*other.m_value) : nullptr)
{
}
HostRuntimeInputSlot& HostRuntimeInputSlot::operator=(const HostRuntimeInputSlot& other)
{
    if (this == &other)
        return *this;
    if (other.m_value)
        m_value = std::make_unique<core::RuntimeInputMessage>(*other.m_value);
    else
        m_value.reset();
    return *this;
}
HostRuntimeInputSlot::HostRuntimeInputSlot(HostRuntimeInputSlot&&) noexcept = default;
HostRuntimeInputSlot& HostRuntimeInputSlot::operator=(HostRuntimeInputSlot&&) noexcept = default;
void HostRuntimeInputSlot::reset() noexcept
{
    m_value.reset();
}

HostRuntimeInputBatch::HostRuntimeInputBatch() noexcept = default;
HostRuntimeInputBatch::HostRuntimeInputBatch(std::vector<core::RuntimeInputMessage> items)
    : m_items(items.empty() ? nullptr
                            : std::make_unique<std::vector<core::RuntimeInputMessage>>(
                                  std::move(items)))
{
}
HostRuntimeInputBatch::~HostRuntimeInputBatch() = default;
HostRuntimeInputBatch::HostRuntimeInputBatch(const HostRuntimeInputBatch& other)
    : m_items(other.m_items ? std::make_unique<std::vector<core::RuntimeInputMessage>>(
                                  *other.m_items)
                            : nullptr)
{
}
HostRuntimeInputBatch& HostRuntimeInputBatch::operator=(const HostRuntimeInputBatch& other)
{
    if (this == &other)
        return *this;
    if (other.m_items)
        m_items = std::make_unique<std::vector<core::RuntimeInputMessage>>(*other.m_items);
    else
        m_items.reset();
    return *this;
}
HostRuntimeInputBatch::HostRuntimeInputBatch(HostRuntimeInputBatch&&) noexcept = default;
HostRuntimeInputBatch& HostRuntimeInputBatch::operator=(HostRuntimeInputBatch&&) noexcept = default;

bool HostRuntimeInputBatch::empty() const noexcept
{
    return !m_items || m_items->empty();
}
std::size_t HostRuntimeInputBatch::size() const noexcept
{
    return m_items ? m_items->size() : 0;
}
void HostRuntimeInputBatch::clear() noexcept
{
    if (m_items)
        m_items->clear();
}
void HostRuntimeInputBatch::push_back(const HostRuntimeInputSlot& slot)
{
    if (!slot)
        return;
    push_back(*slot);
}
void HostRuntimeInputBatch::push_back(core::RuntimeInputMessage input)
{
    if (!m_items)
        m_items = std::make_unique<std::vector<core::RuntimeInputMessage>>();
    m_items->push_back(std::move(input));
}
core::RuntimeInputMessage* HostRuntimeInputBatch::begin() noexcept
{
    return m_items ? m_items->data() : nullptr;
}
core::RuntimeInputMessage* HostRuntimeInputBatch::end() noexcept
{
    return m_items ? m_items->data() + m_items->size() : nullptr;
}
const core::RuntimeInputMessage* HostRuntimeInputBatch::begin() const noexcept
{
    return m_items ? m_items->data() : nullptr;
}
const core::RuntimeInputMessage* HostRuntimeInputBatch::end() const noexcept
{
    return m_items ? m_items->data() + m_items->size() : nullptr;
}
core::RuntimeInputMessage& HostRuntimeInputBatch::front() noexcept
{
    return m_items->front();
}
const core::RuntimeInputMessage& HostRuntimeInputBatch::front() const noexcept
{
    return m_items->front();
}
core::RuntimeInputMessage& HostRuntimeInputBatch::back() noexcept
{
    return m_items->back();
}
const core::RuntimeInputMessage& HostRuntimeInputBatch::back() const noexcept
{
    return m_items->back();
}
core::RuntimeInputMessage& HostRuntimeInputBatch::operator[](std::size_t index) noexcept
{
    return (*m_items)[index];
}
const core::RuntimeInputMessage& HostRuntimeInputBatch::operator[](std::size_t index) const noexcept
{
    return (*m_items)[index];
}

HostShellCommandSlot::HostShellCommandSlot()
    : m_value(std::make_unique<core::RuntimeShellCommand>())
{
}
HostShellCommandSlot::HostShellCommandSlot(core::RuntimeShellCommand command)
    : m_value(std::make_unique<core::RuntimeShellCommand>(std::move(command)))
{
}
HostShellCommandSlot::~HostShellCommandSlot() = default;
HostShellCommandSlot::HostShellCommandSlot(const HostShellCommandSlot& other)
    : m_value(other.m_value ? std::make_unique<core::RuntimeShellCommand>(*other.m_value)
                            : std::make_unique<core::RuntimeShellCommand>())
{
}
HostShellCommandSlot& HostShellCommandSlot::operator=(const HostShellCommandSlot& other)
{
    if (this == &other)
        return *this;
    m_value = other.m_value ? std::make_unique<core::RuntimeShellCommand>(*other.m_value)
                            : std::make_unique<core::RuntimeShellCommand>();
    return *this;
}
HostShellCommandSlot::HostShellCommandSlot(HostShellCommandSlot&&) noexcept = default;
HostShellCommandSlot& HostShellCommandSlot::operator=(HostShellCommandSlot&&) noexcept = default;
const core::RuntimeShellCommand& HostShellCommandSlot::value() const noexcept
{
    return *m_value;
}

HostShellCommandBatch::HostShellCommandBatch() noexcept = default;
HostShellCommandBatch::HostShellCommandBatch(std::vector<core::RuntimeShellCommand> items)
    : m_items(items.empty() ? nullptr
                            : std::make_unique<std::vector<core::RuntimeShellCommand>>(
                                  std::move(items)))
{
}
HostShellCommandBatch::~HostShellCommandBatch() = default;
HostShellCommandBatch::HostShellCommandBatch(const HostShellCommandBatch& other)
    : m_items(other.m_items ? std::make_unique<std::vector<core::RuntimeShellCommand>>(
                                  *other.m_items)
                            : nullptr)
{
}
HostShellCommandBatch& HostShellCommandBatch::operator=(const HostShellCommandBatch& other)
{
    if (this == &other)
        return *this;
    if (other.m_items)
        m_items = std::make_unique<std::vector<core::RuntimeShellCommand>>(*other.m_items);
    else
        m_items.reset();
    return *this;
}
HostShellCommandBatch::HostShellCommandBatch(HostShellCommandBatch&&) noexcept = default;
HostShellCommandBatch& HostShellCommandBatch::operator=(HostShellCommandBatch&&) noexcept = default;

bool HostShellCommandBatch::empty() const noexcept
{
    return !m_items || m_items->empty();
}
std::size_t HostShellCommandBatch::size() const noexcept
{
    return m_items ? m_items->size() : 0;
}
void HostShellCommandBatch::clear() noexcept
{
    if (m_items)
        m_items->clear();
}
void HostShellCommandBatch::push_back(core::RuntimeShellCommand command)
{
    if (!m_items)
        m_items = std::make_unique<std::vector<core::RuntimeShellCommand>>();
    m_items->push_back(std::move(command));
}
const core::RuntimeShellCommand* HostShellCommandBatch::begin() const noexcept
{
    return m_items ? m_items->data() : nullptr;
}
const core::RuntimeShellCommand* HostShellCommandBatch::end() const noexcept
{
    return m_items ? m_items->data() + m_items->size() : nullptr;
}

void append_shell_command_actions(const HostShellCommandBatch& commands,
                                  std::vector<HostToolingAction>& actions)
{
    for (const auto& command : commands) {
        actions.emplace_back(RuntimeShellCommandToolingAction{.command = command});
    }
}

bool append_admitted_ui_inputs(const HostRuntimeInputBatch& ui_inputs, bool gameplay_eligible,
                               bool history_screen, core::RuntimeShellScreen shell_screen,
                               HostRuntimeInputBatch& out)
{
    bool suppressed = false;
    for (const auto& input : ui_inputs) {
        // The modal Pause and Text Log documents deliberately block ordinary
        // gameplay input. Their history controls request checkpoint replacement,
        // not gameplay progression. Admit only these captured UI requests from
        // the corresponding active system screen; the runtime still validates
        // the exact history target and checkpoint readiness.
        const bool shell_history =
            history_screen &&
            (input.holds<core::RollbackInput>() || input.holds<core::RollforwardInput>() ||
             (shell_screen == core::RuntimeShellScreen::TextLog &&
              input.holds<core::TextLogJumpInput>()));
        if (gameplay_eligible || shell_history)
            out.push_back(input);
        else
            suppressed = true;
    }
    return suppressed;
}

} // namespace noveltea::host
