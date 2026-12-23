# Focused Previews
## Authored Layout Preview Environment

An authored Layout preview is loaded through the typed `load-preview-document` or
`update-preview-document` operation. The operation carries the Layout document and one atomic
environment containing:

- the effective project/custom profile name and native resolution;
- the Layout's resolved UI/text scale inheritance policy;
- the project reference resolution, world-raster policy, and bar color;
- the project accessibility scale policy.

There is no independent preview display-profile mutation. Changing the editor's project/custom
profile control rebuilds the environment used by the next Layout load/update. The native decoder
requires the complete environment for Layout previews and rejects it for unrelated preview kinds.
After validation, the engine commits presentation and RuntimeUI environment changes before
`LayoutRealizer` loads the document into the matching scale-domain context. A subsequent non-Layout
preview restores the preceding presentation and runtime user scales transactionally.

The iframe remains a neutral surface. Neither the custom profile nor the Layout record changes the
React/CSS host rectangle; the engine owns viewport fitting and presentation bars inside the actual
widget surface.


Focused Room preview uses the current `noveltea.room-preview` document and remains passive for
activation. The native dependency graph can report an incomplete owner when a Room has a temporarily
invalid field. Read-only focused previews may still use the current native graph when all incomplete
owners are attributable to individual records, provided none lies inside that preview's dependency
closure. An invalid Room therefore cannot remove unrelated Rooms' images or focused previews;
previews depending on an invalid Room/Asset remain blocked. Unattributed source, localization, or
Project-wide graph uncertainty still blocks preview. Rename/delete/repair and other mutating graph
operations continue to require complete native evidence; preview eligibility never admits mutation.
Its projected snapshot includes eligible Room and Interactable Hotspot geometry so mouse
hover can exercise the same Project/Hotspot cursor arbitration as runtime, but focused preview does not
route presses or releases into semantic Hotspot activation. Play preview uses the normal runtime
projection and full world controller in the same preview executable.

Localization owns one editor-local **Preview Locale** selection under local editor state. Focused
previews and Play resolve against that selection instead of mutating the Project Source or Default
locale. Any declared locale, including work-in-progress/non-Supported locales, may be selected for
preview; Play enables that locale only in its detached compilation input so the tracked Project locale
policy remains unchanged. Full-game Play treats those detached inputs as explicit build-context
