#pragma once

#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace noveltea::authoring {

// Session-scoped synchronization metadata, not a second authored Project.
// The owner supplies identities from its native record/source contributions.
// Only keys and identities are retained; changed values are read from the
// authoritative contributions when the caller emits the delta.
class WorkingGenerationIndex {
public:
    using Identities = std::map<std::string, std::string>;

    struct Delta {
        std::optional<std::string> base;
        std::string target;
        std::vector<std::string> replacements;
        std::vector<std::string> removals;
    };

    // The transport has at most one outstanding offer. A base equal to that
    // offer is proof of receipt; sending it alone never advances the base.
    // An unknown base must be recovered with an explicitly full offer.
    std::optional<Delta> offer(std::optional<std::string_view> base, Identities current)
    {
        std::shared_ptr<const Generation> origin;
        if (base) {
            if (offered_ && offered_->id == *base)
                acknowledged_ = offered_;
            if (!acknowledged_ || acknowledged_->id != *base)
                return std::nullopt;
            origin = acknowledged_;
        }

        // Stable generation identity for unchanged effective contributions
        // (including an undo back to the acknowledged content). Do not hash
        // the complete Project or concatenate the entry identities.
        std::shared_ptr<const Generation> target;
        if (origin && origin->identities == current)
            target = origin;
        else if (origin && offered_ && offered_->identities == current)
            target = offered_;
        else {
            if (sequence_ == std::numeric_limits<std::uint64_t>::max())
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
                throw std::overflow_error("Working generation identity exhausted.");
#else
                std::abort();
#endif
            target = std::make_shared<const Generation>(
                Generation{"generation:" + std::to_string(++sequence_), std::move(current)});
        }

        Delta delta;
        if (origin)
            delta.base = origin->id;
        delta.target = target->id;
        if (target != origin) {
            for (const auto& [key, identity] : target->identities) {
                if (origin) {
                    const auto previous = origin->identities.find(key);
                    if (previous != origin->identities.end() && previous->second == identity)
                        continue;
                }
                delta.replacements.push_back(key);
            }
            if (origin)
                for (const auto& [key, _] : origin->identities)
                    if (!target->identities.contains(key))
                        delta.removals.push_back(key);
        }
        offered_ = std::move(target);
        return delta;
    }

private:
    struct Generation {
        std::string id;
        Identities identities;
    };
    std::uint64_t sequence_ = 0;
    std::shared_ptr<const Generation> acknowledged_;
    std::shared_ptr<const Generation> offered_;
};

} // namespace noveltea::authoring
