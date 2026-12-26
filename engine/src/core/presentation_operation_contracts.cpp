#include "noveltea/core/presentation_operation_contracts.hpp"

namespace noveltea::core {

AuthoredPresentationOperation::~AuthoredPresentationOperation() = default;
AuthoredPresentationOperation::AuthoredPresentationOperation(
    const AuthoredPresentationOperation&) = default;
AuthoredPresentationOperation&
AuthoredPresentationOperation::operator=(const AuthoredPresentationOperation&) = default;
AuthoredPresentationOperation::AuthoredPresentationOperation(
    AuthoredPresentationOperation&&) noexcept = default;
AuthoredPresentationOperation&
AuthoredPresentationOperation::operator=(AuthoredPresentationOperation&&) noexcept = default;

bool AuthoredPresentationOperation::operator==(const AuthoredPresentationOperation& other) const
{
    return value == other.value;
}

} // namespace noveltea::core
