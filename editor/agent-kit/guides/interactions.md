# Verbs, Interactions, Offer Discovery, and Command Builder

NovelTea resolves semantic commands independently of the geometry used to pick subjects. Exact
schemas live in [`../reference/records/verbs.md`](../reference/records/verbs.md),
[`../reference/records/interactions.md`](../reference/records/interactions.md), and
[`../reference/common.md`](../reference/common.md).

## Subjects and selectors

- Live subjects are **Characters**, **exact Interactable Instances**, and **owner-qualified
  Features** (`room:<id>#<feature>` or `interactable:<instance-id>#<feature>`). Bare Feature IDs
  and Interactable Definitions are never live subjects.
- World subjects must satisfy the Current Room's `Reachability` policy (distant rules may admit
  specific Verbs or an approach Exit; exact subject rules outrank slot groups, then Room rules).
  Visible, enabled Inventory-held Instances are eligible subjects, including for Command Builder
  capture.
- Selector union: `any-subject`, family, Trait (live effective), Interactable Definition (immutable
  origin), reusable Interactable Feature, qualified identity pattern (one trailing `*`), or exact
  identity.

## Named slots and `bindingOrder`

- Command identity is the set of `{slotId, subject}` named bindings—array order is never semantic.
- Every rule and complete command binds each Verb slot once. `bindingOrder` also lists each slot
  once and controls progressive Command Builder selection/presentation order only.
- Localized Verb templates can reorder `{slot-id}` placeholders freely. Relationship constraints
  (for example forbidding self-targeting) belong in Guards, not slot ordering.

## Offer discovery is not execution authority

- Explicit Verb Offers and rule-derived Offers control **subject-first discovery only**. `offer: null`
  opts a rule out of discovery without forbidding direct complete-command execution.
- Rule Guards and `priority` never affect Offer discovery. Offer Conditions inspect only the
  offered starting slot.
- **Discovery resolution (per Verb):** structural specificity (`exact` → longer `qualified-pattern`
  → `trait`/`definition`/`reusable-feature` → `family` → `any-subject`), then lower authored rank,
  then stable declaration ID. Only the winning declaration's Condition runs; a false Condition
  **suppresses that Verb** without falling back to a broader Offer.
- **Open Verb Menu** never auto-executes. **Primary Activate** runs a unique immediately-complete
  primary Offer, otherwise opens the menu (multiple primaries emit an ambiguity diagnostic and open
  the menu).

## Complete-command resolution and fallback

1. Validate Verb availability, live subject eligibility, and slot selector unions.
2. Match Interaction Rules by Verb and named slot selectors (runtime context belongs in Guards).
3. Order matching rules by **structural containment** (narrower selector space first).
4. Evaluate Guards in the narrowest tier; a Guard error faults before behavior.
5. If no Guard passes, fall through to the next broader tier.
6. Among passing rules in one tier, highest **`priority`** wins (priority is **tier-local**, never
   global). Multiple passing rules at the winning priority cause an **ambiguity fault** and execute
   nothing. Declaration order is never a tie-break.

Fallback chain when no rule handles the command: Verb `defaultProgram` → Project
`undefinedInteractionProgram` → localized undefined-interaction response. No parent-Verb traversal.

- **Handled** stops the chain. **Unhandled** allows fallback only before any committed work or
  terminal handoff. **Runtime failure** aborts without fallback.
- Consecutive immediate mutations are atomic; observable/yielding commands establish boundaries
  after which failure does **not** rewind earlier mutations.

## Command Builder lifecycle

- Multi-slot Offers start a transient Builder draft seeded with the offered subject's starting slot,
  focusing the next unbound slot in `bindingOrder`.
- While active, world/Inventory subject activation captures into the focused slot (including
  eligible owner-qualified Features). Rebinding focuses a filled slot for replacement.
- Submission runs full complete-command validation and resolution (subjects may have changed).
- Drafts are transient (never saved). Stop/reset/load, Room/Flow ownership loss, Project
  replacement, or accepted direct control commands dismiss the draft.
- Built-in Verb Menu and Command Builder selectors for `ui-click` live in
  [`../technical/LAYOUTS.md`](../technical/LAYOUTS.md); never use positional selectors.
