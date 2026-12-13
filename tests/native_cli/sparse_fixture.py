"""Text-preserving setup for tests exercising physical sparse Project sources."""


def with_distribution_notice(source, path, display_name=None):
    """Author a notice whether the original empty list is explicit or omitted."""
    notice = f"  distributionNotices:\n    - path: {path}\n"
    if display_name is not None:
        notice += f"      displayName: {display_name}\n"
    explicit = "  distributionNotices: []\n"
    if explicit in source:
        return source.replace(explicit, notice, 1)
    settings = "\nsettings:\n"
    assert settings in source, "Fixture needs a settings mapping"
    assert "  distributionNotices:" not in source, "Fixture already has authored notices"
    return source.replace(settings, settings + notice, 1)
