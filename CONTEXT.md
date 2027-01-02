# NovelTea

NovelTea is a visual-novel engine and editor. This glossary fixes cross-cutting project language; detailed architecture and behavior remain in the current documentation hierarchy rooted at `docs/OVERVIEW.md`.

## Project artifacts

**Project**:
A NovelTea game in its editable source form. Use **editor project** only when it must be distinguished from a runtime artifact.
_Avoid_: Authoring project in product-facing language
_See_: `docs/engine/PROJECT.md`

**Project Workspace**:
The directory-backed on-disk representation of a Project: its editable filesystem source tree rather than a runtime artifact.
_See_: `docs/editor/project/PROJECT_WORKSPACE_FORMAT.md`

**Project Candidate**:
A selected Project Workspace under examination before admission as the active editable Project. A candidate may be invalid or need repair without replacing an existing active Project.

**Recovery Checkpoint**:
Persisted editor-local evidence of unsaved Project work that may be restored after a restart. It remains separate from the saved Project sources and can conflict with subsequent disk changes.

**Compiled Project**:
The generated gameplay representation produced from a Project for consumption by the native runtime. It is neither editable project source nor the distributable package around that runtime data.
_See_: `docs/architecture/COMPILED_PROJECT_WIRE.md`

**Runtime Package**:
The distributable `.ntpkg` artifact containing a Compiled Project and the runtime resources needed to run it.
_See_: `docs/runtime/PACKAGE_EXPORT.md`

**Prepared Runtime Artifact**:
An immutable, detached export result containing a Compiled Project plus the package metadata, diagnostics, and source identity needed to produce or verify a Runtime Package. It is not itself a Runtime Package.
_See_: `docs/architecture/COMPILING_AND_RUNTIME_ARTIFACTS.md`

## Gameplay

**Archetype**:
A Project-defined immutable reusable gameplay blueprint that may seed a declared or runtime-created Room, Character, or Interactable. It has no semantic identity or mutable state of its own, and runtime code may instead create an instance entirely from explicit compiled vocabulary or another instance's effective configuration.

**Gameplay Instance**:
A Room, Character, or Interactable with its own stable semantic identity and authoritative state, whether declared in the Project or created during a Runtime Session. Runtime-created Gameplay Instances participate in checkpoints until explicitly destroyed.

**Room**:
A semantic gameplay location that owns its local Features, Properties, lifecycle behavior, Exits, Reachability policy, and ordered Stage mount declarations (inline or standalone). A Room acts as the narrative context and interaction lens over its mounted Stages rather than owning a separate non-Stage visual hierarchy.
_See_: `docs/engine/ROOM.md`

**Current Room**:
The optional Room serving as the Runtime Session's active world and exploration context. It is independent of Flow control and may remain current while a Scene or Dialogue is active.

**Active Room Context**:
Engine-owned context for the current continuous stay in a Room, including its source Room, selected entry Exit when applicable, Entry Cause, and Entry Sequence. It is runtime lifecycle state rather than an authored entity or custom Property.

**Room Transition Context**:
Immutable context describing one attempted Current Room transition, including its origin Room, target Room, selected Exit when applicable, Entry Cause, and source Active Room Context. Room lifecycle guards and hooks receive the same context so they can distinguish direction and transition intent without specialized directional hooks.

**Entry Sequence**:
The session-wide ordinal identifying one continuous stay in a Room. It advances on each committed Room entry, including self-loop Exit traversal, but not on recomposition, idempotent assignment, or save restoration. Per-Room visit counts remain authored gameplay state rather than intrinsic Room state.

**Entry Cause**:
The typed intent under which a Current Room transition occurs, such as Exploration navigation or Flow-directed relocation. Room guards, composition, and lifecycle effects may inspect it so player arrival can differ from Scene-directed movement without bypassing Room lifecycle. Restoring a saved Active Room Context is not a new entry.

**Navigation Attempt**:
A player-facing request to traverse an Exit or otherwise navigate through Exploration. Room lifecycle guards and Exit eligibility may reject it and invoke the matching rejection hook.

**Directed Room Change**:
An authoritative Scene- or Lua-directed change of Current Room. Lifecycle guards are evaluated only for diagnostics and cannot veto it; the ordinary successful-transition lifecycle still runs.

**Room Lifecycle**:
The serialized, non-reentrant effect sequence surrounding a Current Room transition. Pure `canLeave` and `canEnter` guards govern player/Exploration navigation; source `onLeaveRejected`, Exit `onRejected`, and target `onEnterRejected` Gameplay Command programs handle expected rejection before the matching `reject-leave` or `reject-enter` Script Hook Registry extension point. Scene- or Lua-directed Room changes cannot be vetoed by these guards, though a false guard produces an internal diagnostic. Before/after Gameplay Command programs and Script Hooks perform effects along a transition that proceeds. Transitions to or from no Current Room run only the applicable half, while save restoration does not run lifecycle.

**Character**:
A semantic person identity whose Traits, Properties, dialogue metadata, and presentation definitions are shared across every representation of that person. A Character may be declared in the Project or created during a Runtime Session.
_See_: `docs/engine/CHARACTER.md`

**Character Presentation**:
One visual occurrence of a Character with independent profile, pose, expression, gesture, speaking, transform, and visibility state. Multiple Character Presentations may represent the same Character simultaneously.

**Character Presentation Profile**:
A named visual realization of a Character—such as layered 2D stage or portrait art, or a 3D Model realization (optionally backed by a Humanoid Rig)—mapping shared semantic Poses, Expressions, Appearances, Gestures, Idles, gaze, and automatic behaviors onto backend-specific presentation definitions.

**Interactable Definition**:
Immutable reusable configuration for one kind of non-Character gameplay object. It supplies presentation, stackability, Traits, Properties, Features, and Inventories as admitted by its configuration, but it is not itself a live semantic identity.

**Interactable Instance**:
An exact live non-Character gameplay identity with one immutable origin Interactable Definition, one authoritative Location, enabled/visible state, effective Traits/Properties, and a positive quantity. Declared and runtime-created Instances use the same identity model and participate directly in Interactions.
_Avoid_: Object, Item, Item Stack
_See_: `docs/engine/INTERACTABLE.md`

**Location**:
The single authoritative semantic destination (Room, Inventory, or Unplaced) of an Interactable Instance, and an optional tracked semantic destination for a Character. Interactable presence derives from Location, whereas Character visual appearances on a Stage may be declared conditionally without changing Location.

**Unplaced**:
A Location state in which a Character or Interactable Instance still exists but belongs to no Room or Inventory.
_Avoid_: Nowhere

**Inventory**:
An owner-local semantic container with stable qualified identity whose members are exact Interactable Instances located in it. Membership does not imply current accessibility or presentation, and an Inventory is not a separate object identity or interaction system.

**Inventory Presentation**:
Runtime UI presentation of one exact owner-qualified Inventory. Rows project exact Interactable Instances and preserve their identities; Layout choice is explicit command Layout, Project default Inventory Layout, then the engine fallback, without creating Item Stack or aggregate-row identities.

**Containment**:
The ancestry formed when an Interactable Instance is located in an owner-local Inventory. Its direct Location remains that Inventory while its ultimate world context follows the Inventory owner chain.

**Reachability**:
The Current Room's three-state Exploration policy (`full`, `distant`, or `visual-only`) determining how visible gameplay entities and mounted Stage Input Regions respond to player interaction from that Room, independent of visual presence on a shared Stage.

**Drop Surface**:
A spatial surface or slot pool on a Stage (such as a 2D mask with optional depth/scale ramp, a 3D surface plane/mask, or named drop slots) claimed by a Room to resolve deterministic placement for dropped Interactable Instances.

**Hotspot**:
A VN-semantic specialization of an Input Region that normally maps pointer input to a semantic interaction subject or Exit navigation target. A Hotspot may instead have the explicit `none` target while its geometry is being authored or intentionally kept inert; such a Hotspot is not hit-tested at runtime. A Hotspot is not itself a gameplay object or behavior.

**Feature**:
A stable owner-local semantic part of a Room or Interactable that can be targeted independently for interaction without being a top-level Project entity. A Feature has no independent Location and follows the semantic context of its owner.

**Anchor**:
A stable occupant-free spatial target (authored on a Room or lowered to a Stage Node) used to position, frame, or arrange presentation occurrences. An Anchor is not a Location and does not own its occupants.

**Room Visual**:
A lightweight Room-owned presentation occurrence with a stable Room-local presentation key but no independent gameplay identity. Conventional roles such as background remain Room Visual roles rather than separate semantic entities. A Room Visual may realize a Feature, but it has no Location, Properties, Traits, Inventory, or interaction behavior of its own.

**Room Presentation**:
The derived description of how a Room is presented in a particular presentation context, assembled from Room declarations, semantic state, and desired presentation intent. Current-Room and Scene-staged presentations are distinct contexts; a Scene may stage a Room Presentation without changing the Current Room or running Room lifecycle. A Room Presentation is not an independently authoritative or saved copy of the Room.

**Room Resolution**:
The deterministic derivation of Room Presentation from mounted Stages, Room declarations, semantic state, and scoped presentation intent. Optional pure Stage and Room resolution hooks may modify only a temporary presentation draft and cannot perform gameplay side effects.
_Avoid_: Room Composition

**Exit**:
A stable Room-owned directed navigation edge naming a target Room. Exits define authoritative Room topology; traversing one uses canonical Room lifecycle and creates a new Active Room Context even when it targets the Current Room.

**Exploration**:
Player interaction with the Current Room and its available semantic subjects. Current Room supplies the world context, while Flow and UI input policy determine whether Exploration is admitted.

**Verb**:
A named interaction intent whose localizable sentence template declares stable named subject slots that are progressively bound in one locale-independent selection order. Localized placeholder order affects presentation, not command construction.
_See_: `docs/engine/VERB.md`

**Verb Offer**:
A subject-first discovery affordance that associates a Verb's starting slot with a Subject Selector and determines whether that Verb appears for a selected subject. An offered Verb is plausible rather than guaranteed to succeed, and its absence does not prohibit an otherwise valid command submitted through another authorized path.

**Offer Condition**:
A pure runtime condition that determines whether a matching Verb Offer is currently presented. It controls discovery in the interaction UI rather than which behavior handles a completed command.

**Primary Activate**:
A semantic request to use a subject's unique resolved primary Verb Offer, falling back to opening its Verb menu when no unambiguous primary exists. Physical mouse, touch, keyboard, and controller mappings belong to input policy.

**Open Verb Menu**:
A semantic request to present the contextual Verb Menu for one exact subject and its resolved Verb Offers without automatically selecting a primary offer. Choosing a one-slot Verb may submit the complete command directly; choosing a Verb that still needs bindings begins the separate Command Builder flow.

**Verb Menu**:
The contextual Layout presentation of resolved Verb Offers for one exact subject. It is distinct from the Command Builder, may use the Project's default Verb Menu Layout or the built-in fallback, and may receive the activation Trigger Context that opened it.

**Property**:
A declared typed custom value in global gameplay state or attached to a supported gameplay identity, read and written through the explicit Property API. Every runtime Property override is saved; transient authored state belongs in Lua rather than a second Property persistence class.

**Condition**:
A pure recursive boolean gameplay expression shared by Room eligibility/lifecycle, Verb discovery, Interaction Guards, Dialogue/Scene branches, Hotspots, Maps, and other admitted hosts. Hosts constrain available typed operands rather than defining private condition languages.

**Gameplay Command**:
A typed unit of ordinary gameplay mutation, Flow handoff, feedback, or explicit Lua escape shared by Interactions, Dialogue effects, Room lifecycle programs, and admitted Scene gameplay-mutation surfaces. Hosts constrain which commands and operands are legal rather than defining parallel command vocabularies.

**Global Property**:
A Property declared in the Project-wide gameplay-state scope rather than on a gameplay identity. It is accessed through the Game facade without making Project, Running Game, or Runtime Session into a property-bearing semantic entity.

**Variable**:
The editor-facing term and management surface for a Global Property. The compiled/runtime model has only Properties and does not create an independent Variable state system.

**Trait**:
A named, discoverable gameplay capability schema that requires or configures ordinary declared Properties on entities carrying that capability. Traits are composition, not inheritance, and do not create a separate value namespace.

**Typed Selector**:
A selector over one addressable semantic kind and a stable qualified-identity pattern, used by systems such as hook registration. Exact identities and trailing namespace wildcards support deterministic specificity without creating entity inheritance, ownership, or a cross-kind untyped namespace.

**Subject Selector**:
A reusable typed selector over gameplay subjects using subject family, exact or qualified-wildcard identity, Traits, and Interactable Definition where applicable. Verb slots, Verb Offers, Interaction Rules, and future gameplay features may share this vocabulary without making it Interaction-owned.

**Command Draft**:
Transient Command Builder state containing a selected Verb and zero or more bound subject slots while a complete command is constructed. It is never saved; subject changes are reported for Layout-controlled reconciliation, while runtime may terminate the Builder when interaction control itself ends.

**Command Builder**:
The replaceable System Layout Role that owns subject-first Verb presentation and optional Command Draft state while holding exclusive gameplay-subject selection capture. Runtime owns offer resolution, final command validation, capture lifecycle, and forced termination when interaction control ends.

**Interaction**:
A single-winner rule that structurally matches a complete Verb command and whose Interaction Guard determines whether its behavior may execute.
_Avoid_: Action
_See_: `docs/engine/INTERACTION.md`

**Interaction Guard**:
A pure runtime condition that determines whether a structurally matching Interaction Rule is eligible to handle a complete command. It does not implicitly control whether the Verb is offered during subject-first construction.

**Interaction Behavior**:
The compact handled result of one selected Interaction Rule: an optional atomic typed effect batch followed by at most one terminal response or Flow handoff. Guard-based decline drives fallback before execution; a started behavior either handles the command or fails.

**Interaction Response**:
A localized terminal message emitted by an Interaction Behavior with an explicit immediate or acknowledgement-awaited completion policy. The active interaction System Layout owns its presentation, while runtime retains its semantic content, causal identity, and Flow completion contract.

**Scene**:
A Project-defined immutable visual-novel orchestration program for authored presentation and gameplay steps. It has no semantic gameplay identity or mutable gameplay state of its own.
_Avoid_: Cutscene
_See_: `docs/engine/SCENE.md`

**Scene Invocation**:
One runtime occurrence of a Scene with its own execution position, waits, presentation scope, and causal ancestry. Multiple invocations of the same Scene remain distinct.

**Scene Stage**:
The Stage-selection policy local to one Scene Invocation — choosing inherited presentation, a staged Room Presentation, or a blank Stage — distinct from a Stage presentation root itself. Presentation mounted by the invocation ends with it unless an Event explicitly targets a longer-lived owner; staging a Room does not change Current Room, admit Exploration, or run Room Lifecycle.

**Scene Event**:
A stable authored item in a Scene's ordered semantic timeline. A control-changing Event forms a runtime suspension or continuation boundary without requiring authors to arrange Scene content as a graph of labeled groups.

**Scene Outcome**:
An optional declared named result returned by a completed Scene Invocation for its awaiting caller to handle. It is call-control data rather than durable gameplay state.

**Complete Game**:
The explicit terminal Flow action that ends the current Runtime Session as a completed playthrough and returns control to the Project's title/start screen. Credits or other ending presentation occur before it through ordinary Flow.

**Scene Text**:
ActiveText-compatible text authored directly in a Scene for narration, captions, inner monologue, and other presentation that does not require Dialogue's conversation model. The dedicated Scene Text System Layout Role owns its presentation and acknowledgement surface.

**Scene Choice**:
A generic player decision authored by a Scene and presented through the dedicated Scene Choice System Layout Role. Dialogue choices remain part of the Dialogue Layout contract rather than using this role.

**Dialogue**:
A specialized conversation graph with its own authored flow, conversation presentation state, optional Layout override over the dedicated Dialogue System Layout Role, and mutable execution position.
_See_: `docs/engine/DIALOGUE.md`

**Dialogue Window**:
The engine-retained active presentation window of a Dialogue Invocation—holding either the current line (`replace`) or a bounded sequence of recent lines and optional player choices (`append`) together with their localized occurrences and extensible `PersistableValue` metadata—so ADV, NVL, speech-bubble, and chat Layouts reconstruct identically across Save/Load, Rollback, and locale switching.

**Dialogue Cue**:
A typed presentation action associated with a point or span in a Dialogue Line, such as a sound effect at a word or a Character Expression over a phrase.

**Line Interrupt**:
A declared response to an Input Action, Dialogue Layout control or Layout Signal that abandons the current Dialogue Line and transfers control to a Dialogue block or through a Dialogue Handoff.

**Interrupt Continuation**:
The return position a Dialogue Invocation keeps when a Line Interrupt opens a branch that can return to the interrupted Line or continue with the next eligible Line.

**Statement Navigation**:
Player-directed movement to the previous or next eligible Line in a Dialogue Sequence. Each destination is a new visit within the ongoing conversation, distinct from Rollback.

**Dialogue Handoff**:
An engine-owned pause that returns control from an active Dialogue to the next sequential Event of its direct awaiting Scene caller without ending the Dialogue Invocation. A later Scene Event may resume that exact Dialogue from its retained conversation position.

**Voice Cue**:
A Dialogue Cue that associates a voice recording with a Dialogue Line or part of a Line.

**Voice Playhead**:
The current position in the recording for one occurrence of Voice playback. Two simultaneous readings by the same speaker have separate Voice Playheads.

**Speech Sidecar**:
The set of time-based speech tracks associated with one concrete Audio Asset. Languages that use the same recording through that Asset share its Speech Sidecar.

**Reveal Timing Track**:
A mapping between positions in one voice recording and the boundaries of visible graphemes in a particular text realization. The same recording can have distinct mappings for different translations.

**Viseme Track**:
A recording-scoped sequence of sparse canonical 15-viseme keyframes stored in a Speech Sidecar on the recording's absolute millisecond timeline, sampled from the live Voice Playhead independently of text-locale matching to drive stylized mouth animation.

**Map**:
An optional, typically image-backed authored presentation and selection projection over Rooms and authoritative Room exits. It does not define a second navigation topology; generated graph layout is only an authoring convenience.
_See_: `docs/engine/MAP.md`

**Map Location**:
The single Map-local presentation entry and semantic UI target for one Room on one Map. It may use multiple disjoint normalized image-space regions with arbitrary polygon boundaries without duplicating the Room or creating another gameplay place; simpler editor shapes are authoring conveniences.

**Map Connection**:
A Map-local presentation record and semantic UI target over one directed Exit or an explicitly grouped reciprocal Exit pair. Its endpoints derive from the referenced Exits and Map Locations, while optional path or hit-test geometry remains purely presentational.

## Resources and UI

**Layout**:
An authored runtime UI document or fragment.
_Avoid_: UI Layout
_See_: `docs/engine/LAYOUT.md`

**Layout Mount**:
One engine-owned runtime occurrence of a reusable Layout, with its own identity, owner scope, presentation placement, and lifecycle policy. A Layout Mount ends automatically with its owner rather than being owned by Lua state or RmlUi elements.

**Layout Mount Context**:
The per-occurrence Layout-facing context containing one Mount's identity, contract inputs, Layout Signal emitter, and local UI state. Layout Mount Contexts are distinct even though their scripts share the Project's Lua VM, global `Game` API, and imported modules; local state persists only through an explicit Layout persistence contract.

**Trigger Context**:
An immutable engine-owned snapshot of activation pointer/source geometry carried by contextual Layout presentation. A receiving Layout transforms it into its own logical coordinate space for anchoring without retaining DOM, Hotspot, renderer, or live world-object handles.

**Layout State Slot**:
An engine-owned persistable state value addressed independently from a Layout Mount by a stable scope, semantic owner, and key. A Slot may outlive an unmounted Layout and hydrate a later Mount, while transient Lua and DOM state remain occurrence-local.

**Layout Contract**:
The typed boundary of a Layout's mount inputs, Layout Signals, HUD Channel and local-state persistence. System Layout Roles have fixed engine contracts. Custom Layouts can declare their own contracts and reuse standard data facets.

**Layout Signal**:
An optional named, typed semantic message emitted by a Layout Mount to its owner. Layout Signals cross the reusable Layout boundary; internal pointer, focus, and other DOM events remain private UI behavior.

**HUD Channel**:
A disposable connection between a Stage Controller and a Layout Mount. The Controller publishes values for the Layout to display, and the Layout sends events back to the Controller.

**System Layout Role**:
An engine-defined runtime UI responsibility, such as the game HUD or pause menu, whose lifecycle, authority, and fallback behavior remain fixed when a Project supplies a replacement Layout.

**Presentation Plane**:
An engine-defined composition stratum that governs how presentation occurrences are ordered and coordinated across runtime UI and other presentation backends. Layout authors choose among admitted planes rather than defining new global planes.

**Persistable Value**:
A backend-neutral data tree containing null, boolean, integer, finite number, string, arrays, and string-keyed objects. It mirrors JSON's value domain without making a JSON document or Lua table authoritative runtime state.

**State Shape**:
A Project-authored description of the Persistable Values a field accepts, built from booleans, integers, numbers, strings, arrays and objects. A HUD Channel may also explicitly allow any Persistable Value.

**Desired Presentation State**:
Typed reconstructible intent describing what should currently exist in a presentation context. It remains authoritative independently of finite operations and disposable backend realization.

**Presentation Operation**:
Ordered finite or one-shot presentation or audio work with an explicit semantic lifecycle, skip behavior, replacement target, and checkpoint policy. Operation progress is not Desired Presentation State.

**Stage**:
A spatially homogeneous presentation root owning one coordinate space (`2D Canvas` or `3D World`), a hierarchy of Stage Nodes, active camera-to-viewport outputs, presentation ownership, and a continuity policy (`room-local` reset by default, or `continuous` across Rooms that mount it). Stages may be authored inline inside a Room or as standalone reusable records, and multiple Stage outputs may compose together across coordinate spaces (such as a `3D World` Stage layered beneath a `2D Canvas` foreground Stage and Screen UI).

**Stage Mount Slot**:
A name within a presentation owner's scope for a placement of a Stage. Two slots can refer to the same Stage definition, and different Rooms can use different slot names for a shared continuous Stage.

**Stage Node**:
A hierarchical spatial node within a Stage carrying three distinct identity layers — authored record/node identity, durable restorable occurrence key (owner projected via `SavedPresentationOwner`, Stage mount slot, ordered Composition instance path, and terminal node ID/path), and live handle generation (preserved across recomposition, invalidated on unmount/remount) — plus a 2D/3D transform and optional typed attachments such as visuals, meshes, models, text, cameras, lights, input regions, world-projected layouts, drop surfaces, audio sources, simulation surfaces, particle emitters, or a Stage Controller.
_Avoid_: VisualNode, TextNode

**Video Asset**:
An imported moving image with its own source timeline and any embedded audio. A Stage visual, an Animation motion, and Cinematic Playback can refer to the same Video Asset.

**Source Video**:
The original media for a Video Asset or one of its localized variants. It is the reference for picture quality, timing and any embedded audio.

**Prepared Video**:
A playable representation of a Source Video that meets the requirements of an editor preview or a distribution target. Several uses of the same source can share a Prepared Video.
_See_: `docs/adr/0021-video-preparation.md`

**Video Alpha Mask**:
The per-pixel opacity of a video picture, supplied by embedded transparency or a separate image or synchronized video. It defines visible coverage and can also inform visual-alpha hit testing.

**Animation**:
A reusable raster resource with a logical canvas and named motions. Each motion describes a sequence of Image Assets or a segment of a Video Asset.
_See_: `docs/engine/ANIMATION.md`

**Cinematic Playback**:
Playback of a Video Asset with optional synchronized subtitles and embedded or external audio. Stage visuals and Animation motions use the picture alone.

**Playback Instance**:
One independently controlled playback of a Stage visual or cinematic, with its own position and playback state. Several instances can use the same Video Asset or Animation.

**Playback Marker**:
A named position on a Video Asset's timeline or an Animation motion's timeline that authors can seek to or wait for. Video Asset markers are shared across placements.

**Model Asset**:
A reusable typed Asset describing imported three-dimensional geometry, its model-local hierarchy, material definitions, optional Humanoid Rig or secondary-motion metadata, and any animation clips (including standalone retargetable humanoid clips).

**Model Occurrence**:
One visual realization of a Model Asset owned by a Stage Node, with independent presentation state and pose.

**Model Node**:
A spatial element within a Model Asset's hierarchy, distinct from a Stage Node and addressed within its owning Model Occurrence.

**Model Clip**:
An animation imported with a Model Asset—either targeting that asset's local nodes directly or authored as a retargetable humanoid clip—that describes how parts of the model change over time. Each Model Occurrence can play it independently.

**Model Binding**:
A stable name declared on a Model Asset for an imported target, such as a Model Node, Model Clip, morph target, or material slot. References to the binding can survive changes to source names or hierarchy when the author updates its mapping.

**Model Socket**:
A connection that lets a Stage Node and its descendants follow a Model Node in a particular Model Occurrence, such as a lantern following a Character's hand.

**Humanoid Rig**:
Optional standardized character metadata on a Model Asset mapping model-local nodes and morph or material targets onto canonical humanoid bones, expressions, eye-gaze controls, constraints, and secondary spring-bone chains for retargeted animation and character presentation.

**Continuous Capture**:
One uninterrupted simulated run of a subject outside gameplay, recorded as evenly timed frames. Unlike a static render, each frame carries on from the motion before it.
_Avoid_: Sequence, clip, Motion Capture

**Capture Manifest**:
The machine-readable description published with a Continuous Capture, stating what was captured, under which settings, and the time of every frame.

**Review Preset**:
A reusable definition of the views, expressions, movements and lighting used to examine an avatar, independent of any particular avatar.

**Avatar Review**:
The set of images, Continuous Captures and findings produced by applying one Review Preset to one avatar, for a person to judge.

**Stage Controller**:
A mount-owned Lua behavior attached to a Stage Node (on a Stage or Composition) that drives disposable subtree visuals, bounded transient child nodes, spatial input handling, and gameplay signals or commands across its owning occurrence lifetime without serializing Lua VM state.

**Stage Activity**:
A modal Scene invocation that mounts a Stage with typed inputs, one primary Stage Controller and an optional overlay Layout under a checkpoint barrier. It suspends Room Exploration and Scene Flow while keeping Shell UI available, then returns a declared outcome and optional payload on completion.
_Avoid_: Minigame Mode

**Composition**:
An immutable reusable Stage Node subtree (stored under `records/compositions/`) that may be instantiated multiple times—including nested instances up to a bounded depth—with independent stage- and instance-qualified identities, static asset dependency closure, and an encapsulated Composition Contract.

**Composition Contract**:
The declared typed boundary of a Composition's mount inputs, optional Composition Signals, and optional exported Simulation Surfaces. Mounting Stages parameterize a Composition through its declared inputs and sample only declared exported surfaces rather than reaching into arbitrary private descendant nodes.

**Composition Input**:
A named, typed value that a Composition exposes to whoever mounts it. A mount, a Global Property, a Scene, Lua or an outside Motion Track may change it; Nodes inside the Composition only read it.

**Response Mapping**:
An optional translation on one binding from a numeric Composition Input's range to the bound parameter's own range, so one input can drive several parameters by different amounts.

**Composition Signal**:
An optional named, typed semantic message emitted outward from a mounted Composition instance (from an internal Input Region or a finite coordinator-owned Motion Track marker) to its owning Room, Stage, or Scene. Internal pointer and visual mechanics remain private to the Composition; ambient looping tracks never emit gameplay signals.

**Motion Track**:
A pure, deterministic, seekable declarative property timeline ($f(t)$) targeting Stage Node transforms, visibility, opacity, text reveal, Material Parameters, or Composition Inputs, authored inline on a Stage or Composition or as a reusable record under `records/motion-tracks/`. Distinct from a raster Animation clip (`records/animations/`), which defines timed image-frame sequences or video segments.
_Avoid_: Stage Animation

**Ambient Motion Entry**:
A named slot on a Stage Node that keeps one Motion Track playing while the Node is mounted. A Node may have several, each with its own timing, and Scenes or Composition Inputs address an entry by its name.

**Reactive Driver**:
A non-seekable, disposable continuous presentation filter (such as pointer parallax, spring, smooth-damp, or noise drift) applied strictly as post-track visual realization on a Stage Node. Its filter state is never saved, resets cleanly on load or rollback, snaps neutrally during static timeline scrubbing, does not shift gameplay Input Region picking geometry, and cannot mutate authoritative gameplay state.

**Input Region**:
A spatial hit-test and optional shader-highlight geometry attachment on a Stage Node—using 2D shapes or configurable masks (with hit tolerance), 3D primitive meshes, or 3D volumes—that resolves ray or 2D pointer intersections into a structured hit result (Stage Node, Input Region, local and world intersection positions, 3D ray distance, and optional UV coordinates and surface normal) for semantic VN targets, world-projected Layouts, or scripted controllers.

**Collider**:
A Stage Node attachment defining a solid obstacle, a trigger zone or a containment boundary for spatial queries within one mounted Stage. A Collider and an Input Region can describe different parts of the same Node.

**Stage Output**:
A view of a Stage through one of its Cameras, directed to a viewport or a Render Surface. Several Stage Outputs can show the same Stage from different viewpoints, and Nodes of that Stage, or of a sibling mount in the same Room, Session or Scene, can show a Render Surface output as a camera feed.

**Stage Output Postprocess Chain**:
An ordered sequence of postprocess Material Applications authored for one Stage Output. It processes the completed SDR picture before other Stages or the viewport use it.

**Render Surface**:
A pooled offscreen rendering target owned by the graphics host that may receive a Stage camera output, flattened Stage Node subtree, or world-projected Layout and be sampled as a Material texture input under validated acyclic producer-before-consumer scheduling.

**Simulation Surface**:
A disposable, occurrence-scoped persistent GPU data field attached to a Stage Node that advances over time from its previous state and can be sampled by Materials or exported from a Composition.

**Particle Emitter**:
A primary drawable Stage Node attachment that simulates and renders a bounded pool of disposable GPU-driven particles in 2D Canvas or 3D World space.

**Spatial Impulse**:
A transient, disposable localized stimulus from pointer interaction, a Stage Controller, or a Scene cue injected into a Simulation Surface, Particle Emitter, or Reactive Spring without mutating authoritative gameplay state.

**Compositing**:
An optional Stage Node attachment that controls how a drawable or flattened subtree combines with its backdrop. It can also limit the visible area of a node's children.

**Visual Mask**:
A field of coverage values, read from an image or a live Stage Output, that controls how much of a drawable or flattened subtree is visible. It is independent of the source picture's own transparency and the hit geometry of an Input Region.

**Emission Mask**:
An image channel that controls how much light each part of the artwork contributes through Compositing emission. It leaves the artwork's opacity unchanged.

**Grid Deformation**:
A visual change to the shape of subdivided artwork or a plane, controlled by a Stage Node's Deformation attachment. The underlying Input Region retains its undeformed shape.

**Camera Selection**:
The choice of which Camera on a mounted Stage supplies a particular Stage Output. Two outputs can select the same Camera and share its pose and lens.

**Camera View**:
The engine-owned framing and projection configuration (`Canvas2D`, `Orthographic3D`, or `Perspective3D`) of a `Camera` attachment whose spatial pose is derived solely from its owning Stage Node transform. It is normally static unless explicitly moved by a Presentation Operation or controller.

**Light**:
A spatial illumination attachment on a Stage Node (such as ambient/hemisphere fill, directional, point, or spot light) whose position and direction derive solely from its owning Stage Node transform.

**Camera Focus**:
A temporary Presentation Operation that frames a captured presentation occurrence or Room Anchor, optionally holds, and returns to the unchanged desired Camera View. It does not continuously follow its target.

**Camera Bounds**:
The optional authored limits within World Presentation Space against which Camera Views and pan endpoints are validated. Temporary emphasis may use an explicit overscan or edge-fill policy rather than silently changing the desired View.

**World Presentation Space**:
The logical project-reference coordinate domain containing a Room Presentation's backgrounds, Room Visuals, Anchors, and presentation occurrences. Camera View selects its visible rectangle; the space is presentation geometry rather than semantic Location.

**Material Parameter**:
A typed shader-uniform value exposed through a Material for one presentation occurrence. Lua may change it through validated Desired Presentation State, or it may read from an explicit Property or standard engine binding; it is not a mutable global Material resource or backend uniform handle.

**Material Clock Policy**:
The declared gameplay or unscaled-presentation clock that drives an occurrence's continuous Material time input. Elapsed phase is disposable realization; semantically meaningful phase must be an explicit Material Parameter.

**Font Family**:
A named Project typography family mapping a required regular font Asset plus optional bold, italic, and bold-italic font Assets and a synthetic-style fallback policy. Logical font references across Text Styles, font stacks, and ActiveText markup address Font Families rather than individual font face files.
_See_: `docs/rendering/TEXT_IMPLEMENTATION.md`

**Text Style**:
A reusable authored typographic preset defining a Font Family, size, color, spacing, OpenType features, native outline/shadow/glow styling, optional default text Material, and optional locale-specific overrides. Text Styles may inherit from another Text Style and are shared across ActiveText UI and Stage Node Text attachments.
_See_: `docs/rendering/TEXT_IMPLEMENTATION.md`

**Postprocess Effect**:
An owner-scoped Desired Presentation State instance that applies a postprocess Material and Material Parameters at a closed world or full-game-viewport scope. Ordered instances form a bounded linear stack rather than an arbitrary render graph.

**Audio Purpose**:
The semantic role of an audio intent: Music, Ambience, Voice, Sound Effect, or UI Sound. Purpose informs mixing and default policy but does not by itself decide whether playback is desired, looping, awaited, causal, or disposable.

**Audio Owner**:
The typed runtime owner whose lifetime governs an audio instance, such as the Runtime Session, Active Room Context, Flow invocation, Layout Mount, or Shell. Ownership is independent of Audio Purpose and pause behavior.

**Audio Pause Policy**:
The declared rule for whether an audio instance follows gameplay pause, follows its owner's policy, or continues on unscaled presentation time. It is independent of Audio Purpose and Audio Owner.

**Audio Source**:
A Stage Node attachment that plays an audio Asset from the Node's position. A cue can also use a Node as its origin without an Audio Source attached.

**Stage Video Soundtrack**:
The embedded audio of a Video Asset, played by a direct Stage video that opts in. It follows that placement's Stage Playback Instance and is neither an Audio Source nor Cinematic Playback.
_Avoid_: Video Audio Source

**Audio Listener**:
The point of view from which the player hears one mounted Stage. Its Camera normally supplies that point of view, and the Stage can designate another Node.

**Audio Spatial Binding**:
An optional Stage Node, Character presentation or Room Anchor that gives an audio instance its position. The instance keeps its own Audio Owner. Its mix comes from that position relative to the Audio Listener of the same Stage, and it either keeps the position it had when the sound started or follows it.
_Avoid_: Audio Pan Source

**Audio Filter**:
An owner-scoped Desired Presentation State audio DSP effect (such as high-pass, low-pass, or reverb) targeting an Audio Purpose bus or a specific desired audio instance. Its declared target parameters reconstruct across Save/Load and Rollback under owner precedence, while DSP delay lines, filter history, and parameter transition ramps remain strictly Disposable.

**Speech Signal**:
A strictly Disposable, speaker-attributed live presentation level derived from active Voice loudness (RMS), active ActiveText glyph delivery, or both (`auto`). It drives Character speaking animations and speech-reactive Stage Node Reactive Drivers without entering SessionState or shifting gameplay picking.

**Ambience**:
Environmental audio whose intended semantic purpose is to establish the sound of a place or situation.
_Avoid_: Ambient

**Asset**:
An imported project resource such as an image, font, audio file, script, shader source, data file, or opaque binary, addressed through stable project asset identity and metadata.
_See_: `docs/engine/ASSET.md`

**Asset Attachment**:
An explicit Project-relative file relationship owned by an Asset, recording a purpose such as Distribution Notice, Authoring Source, or Reference. The underlying physical Project file may be shared across Assets without becoming a registered runtime Asset.
_See_: `docs/engine/ASSET.md`

## Runtime

**Flow**:
The engine-owned progression of Scene, Dialogue, Interaction, and Room-transition execution, including their calls, returns, and waits. Flow determines which authored sequence currently has control while remaining independent of the Current Room.

**Execution Provenance**:
The runtime-maintained causal ancestry of commands, Interactions, Scenes, Dialogues, Lua invocations, navigation, and significant typed operations. Immediate-parent and root-cause relationships support Flow ownership, cancellation, diagnostics, and debugger explanation without being manually passed or fabricated by authored code.

**Script Suspension**:
A yield-capable Lua invocation paused through an awaitable NovelTea operation on an engine-owned typed wait, then resumed or cancelled by its exact invocation identity. It remains part of Flow but is opaque to checkpoint persistence; synchronous script contexts and unregistered raw coroutine yields cannot create one.

**Hook Registry**:
The general runtime mechanism that associates supported hook kinds with Typed Selectors and handlers. Hook families define their valid semantic kinds and context; exact identity, longest matching namespace prefix, and catch-all registrations resolve deterministically across Rooms and other addressable kinds.

**Gameplay Identity Reference**:
A Lua-facing typed reference to one declared or runtime-created Gameplay Instance, represented by its kind and stable ID rather than copied state or ownership of a C++ gameplay object. Archetypes use a distinct reference type; each operation resolves current instance state through the active invocation's capabilities, so a stored reference cannot retain authority, backend access, or a stale runtime object.

**Running Game**:
The lifetime owner that joins one loaded immutable runtime package with one mutable Runtime Session.
_See_: `docs/architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md`

**Runtime Session**:
The authoritative mutable gameplay execution context for one Running Game.
_See_: `docs/architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md`

**Runtime Publication**:
An immutable coherent set of runtime projections derived from one settled logical state revision for consumers such as presentation and runtime UI.
_See_: `docs/architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md`

**Save Contract**:
The compiler-derived compatibility identity covering persistent declarations and save-addressable checkpoint structure for a Project. Restoration rejects a mismatched Save Contract rather than migrating, dropping, or defaulting saved state.

**Bootstrap Module**:
The one explicit Project script entry that runs synchronously in every fresh Project Lua VM to construct state-independent functions, imports, controllers, and hook registrations. It cannot read or mutate gameplay state. Other Script Modules execute only when imported, referenced by a supported hook mapping, or invoked explicitly.

**Script Module**:
A Project-owned Lua resource imported by stable identity through the Project's VM-local cached loader. Its first-load initialization is synchronous, non-yielding, and independent of gameplay state; exported functions may use the capabilities of their invocation context, while an unused and unreferenced Script Module does not execute.

**Hook Module**:
A Script Module explicitly referenced by a supported hook mapping and therefore loaded automatically during registry construction so its named handlers can be resolved before the Hook Registry freezes. A dedicated file paired with one definition is an editor convenience rather than exclusive module ownership or implicit top-level gameplay execution.

**Pure Script Context**:
A synchronous Lua evaluation context, such as a condition, text expression, or lifecycle guard, that may observe admitted authoritative state but cannot leave mutations in gameplay state, Lua globals, module state, closure state, or the module cache. Room Resolution is a specialized Pure Script Context whose only mutable target is its temporary presentation draft.

**Game Ready Hook**:
The synchronous, non-yielding `on_ready` lifecycle handler that rebuilds transient Lua state after authoritative gameplay state has been established in a fresh VM. It runs for new game, reset, and save restoration, may read current gameplay state and mutate only transient Lua state, and is presented to authors as **On Game Ready**.

**Hydration**:
The save-restoration phase that establishes validated authoritative state in a fresh candidate session before the shared Game Ready Hook rebuilds transient Lua state. Hydration never reruns the entrypoint, Room lifecycle, crossed cues, or restored Flow instructions, and failure rejects the candidate restoration atomically.

**Checkpoint Boundary**:
A semantic execution position at which settled runtime state is technically serializable and coherent as a resumable gameplay checkpoint. Boundary policies are extensible by execution family; Property mutations or presentation work do not promote a checkpoint until the owning unit reaches an eligible boundary.

**Retained Save**:
A save operation that immediately writes the latest valid in-memory checkpoint, which may intentionally predate current transient or unfinished work.

**Deferred Save**:
A save operation that waits for and writes the first valid checkpoint promoted after the request.

**Player Profile**:
An isolated per-player persistence space beneath a Project's storage root owning its own user settings, save slots, and cross-playthrough progression (`PlayerProfileState`: monotonic seen-content ledger and declared unlocks, plus non-rewinding typed profile properties). Creating a new Player Profile starts with empty saves and fresh progression, with optional settings copy from an existing profile; durable profile writes commit only when their owning runtime transaction is accepted and do not revert when a session rewinds.

**Rollback**:
Time-travel session rewind over a bounded in-memory ring buffer of structured Save File Format V1 payloads captured at player-facing wait boundaries and modal `Stage Activity` pre-entry boundaries, paired with a forward **Rollforward** stack that clears upon diverging player input. Rollback restores authoritative session, presentation, and audio state through canonical Hydration without reverting the active Player Profile.

**Input Action**:
A named semantic player control—either an engine-defined VN/Shell action (such as continue, rollback, auto-advance, skip, hide UI, or quick save) or a Project-declared custom action—bound to platform-neutral key and gamepad inputs that players may remap in user settings and that `Stage Controller`s may query.
