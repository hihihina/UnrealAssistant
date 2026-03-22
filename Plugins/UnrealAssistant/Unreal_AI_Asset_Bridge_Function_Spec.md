# Unreal AI Asset Bridge Functional Specification

Status: Draft v0.1  
Project codename: `UnrealAssistant`  
Document purpose: Define the target product and implementation boundaries for an Unreal Editor plugin that allows AI agents to read, create, and modify Unreal assets directly through machine interfaces instead of manual editor interaction.

## 1. Background

Current Unreal + AI collaboration is inefficient:

- The human creates C++ classes, Blueprints, montages, and assets manually in Unreal Editor.
- The AI only writes source code, scripts, or text instructions.
- The human returns to Unreal to complete the actual asset operations.

This project changes that model.

The goal is to let an AI agent directly operate Unreal Engine content through a plugin, so the workflow becomes:

1. The user describes intent.
2. The AI reads Unreal assets through a machine-facing interface.
3. The AI creates or edits Unreal assets.
4. Unreal validates, compiles, saves, audits, and supports rollback.

This is not a generic JSON editor.  
This is an AI-to-Unreal execution bridge.

## 2. Product Positioning

The plugin is a local Unreal-side execution layer for external AI systems.

It must provide:

- A stable machine interface for asset discovery and manipulation.
- A JSON representation of supported Unreal assets.
- A safe patch/apply workflow.
- Undo, audit, and revert capabilities.
- Minimal manual editor interaction.

The plugin is not intended to:

- Directly binary-edit `.uasset` files.
- Require the user to manually select and open assets one by one for normal use.
- Depend on UI widgets as the primary operating mode.

## 3. Core Product Principle

All asset modification must happen through Unreal Engine APIs inside Unreal Editor or Unreal commandlet/runtime contexts.

The system must never treat `.uasset` as a directly editable file format.

Correct model:

- AI sends commands.
- Plugin interprets commands.
- Unreal modifies loaded assets.
- Unreal compiles/saves.
- Plugin records audit and rollback data.

Incorrect model:

- AI edits `.uasset` bytes directly.

## 4. Goals

### 4.1 Primary Goals

- Allow AI to inspect Unreal assets without manual per-asset editor actions.
- Allow AI to export supported assets to stable JSON views.
- Allow AI to create new assets from commands/templates.
- Allow AI to modify supported assets by applying structured patches.
- Provide editor-session undo support.
- Provide persistent audit and revert support.
- Support both interactive and automation workflows.

### 4.2 Secondary Goals

- Provide a lightweight in-editor console/UI for debugging and manual fallback.
- Make exported JSON deterministic and diff-friendly.
- Support incremental rollout by asset type.

### 4.3 Non-Goals for MVP

- Full arbitrary Blueprint graph reconstruction and round-trip editing.
- Full arbitrary UObject universal serialization.
- Multi-user network collaboration beyond local machine use.
- Direct remote internet exposure.

## 5. Users and Usage Modes

### 5.1 Primary User

- A developer working with an external AI assistant that has filesystem and command-line access.

### 5.2 Secondary User

- A developer who wants to inspect audit history, manually verify diffs, or trigger rollback.

### 5.3 Usage Modes

- Interactive mode: Unreal Editor is open, plugin exposes a local machine interface.
- Batch mode: Unreal runs headless through `UnrealEditor-Cmd.exe` or commandlet for one-shot jobs.
- Debug mode: Editor Utility Widget or tab shows current service state, request history, and audit logs.

## 6. High-Level Requirements

The plugin must support four capability groups.

### 6.1 Read

- List assets by path, class, name, tag, or custom filter.
- Resolve asset metadata.
- Export supported assets to JSON.
- Export partial structured views of supported assets.

### 6.2 Create

- Create new assets from explicit request payloads.
- Duplicate existing assets.
- Create from templates where supported.

### 6.3 Modify

- Apply structured patches to supported assets.
- Preview the resulting changes before commit.
- Validate patch targets and property paths.
- Compile/save assets after modification where applicable.

### 6.4 Control and Safety

- Wrap operations in Unreal transactions.
- Write persistent audit entries.
- Support rollback by audit record.
- Surface errors in a machine-readable way.

## 7. System Model

The system should be designed as three layers.

### 7.1 Transport Layer

Responsible for receiving requests from AI clients.

Recommended support:

- Local HTTP bound to `127.0.0.1`
- Optional JSON-RPC style envelope
- Optional commandlet/file-based one-shot execution mode

Reason:

- Easy for AI agents and scripts to call
- Easy to inspect and debug
- Works for both long-running and batch workflows

### 7.2 Bridge Layer

Responsible for:

- Parsing requests
- Resolving asset targets
- Exporting JSON views
- Validating patches
- Managing audit and transaction scopes

### 7.3 Unreal Execution Layer

Responsible for:

- Loading assets
- Modifying objects and subobjects
- Compiling Blueprints
- Saving packages
- Refreshing registries
- Reporting runtime errors

## 8. Interface Model

The plugin should expose a machine-first API. UI is optional and secondary.

### 8.1 Required Interface Types

- Local service mode
- Commandlet mode
- Local JSON file request mode as fallback

### 8.2 Recommended Command Categories

- `ping`
- `list_assets`
- `inspect_asset`
- `export_asset_json`
- `create_asset`
- `duplicate_asset`
- `apply_patch`
- `compile_asset`
- `save_asset`
- `get_audit`
- `revert_audit`

### 8.3 Command Envelope

Recommended common structure:

```json
{
  "request_id": "uuid",
  "command": "apply_patch",
  "dry_run": false,
  "payload": {}
}
```

Recommended response envelope:

```json
{
  "request_id": "uuid",
  "success": true,
  "summary": "Patch applied successfully.",
  "result": {},
  "errors": [],
  "warnings": []
}
```

## 9. Asset Addressing Rules

All assets must be addressable in a stable way.

Required identifiers:

- Unreal object path
- Package path
- Asset class
- Optional exported logical IDs for sub-objects/components

Example:

- Asset path: `/Game/ThirdPerson/Blueprints/BP_Hero`
- Object path: `/Game/ThirdPerson/Blueprints/BP_Hero.BP_Hero`
- Generated Blueprint class path where applicable

Component and nested objects must expose stable IDs where possible, for example:

- `CapsuleComponent`
- `Mesh`
- `ArrowComponent`

If stable names do not exist, exported JSON must include generated stable bridge IDs.

## 10. JSON Representation Rules

The exported JSON is a bridge representation, not a raw engine dump.

### 10.1 Required Properties of Exported JSON

- Human-readable
- Deterministic ordering
- Stable field naming
- Suitable for diff and review
- Suitable for machine patch application

### 10.2 Export Modes

- Metadata only
- Editable view
- Full supported view

### 10.3 JSON Design Rules

- Expose only fields the bridge can safely round-trip.
- Separate `metadata`, `defaults`, `components`, and `editor_state`.
- Avoid exposing transient-only fields unless explicitly needed.
- Include type hints for ambiguous values.

### 10.4 Example Blueprint Export

```json
{
  "asset_path": "/Game/ThirdPerson/Blueprints/BP_Hero",
  "asset_type": "Blueprint",
  "parent_class": "/Script/Engine.Character",
  "defaults": {
    "tags": [],
    "actor_hidden_in_game": false
  },
  "components": [
    {
      "id": "CapsuleComponent",
      "class": "/Script/Engine.CapsuleComponent",
      "properties": {
        "generate_overlap_events": true,
        "collision_enabled": "QueryAndPhysics",
        "collision_profile_name": "Pawn"
      }
    }
  ]
}
```

### 10.5 Example Patch Format

Preferred patch style is operation-based rather than full overwrite.

```json
{
  "asset_path": "/Game/ThirdPerson/Blueprints/BP_Hero",
  "patch": [
    {
      "op": "replace",
      "path": "/components/CapsuleComponent/properties/collision_profile_name",
      "value": "Pawn"
    },
    {
      "op": "replace",
      "path": "/components/CapsuleComponent/properties/generate_overlap_events",
      "value": true
    }
  ]
}
```

Supported patch operations for MVP:

- `replace`
- `add`
- `remove`

Potential later operations:

- `move`
- `copy`
- `rename`

## 11. Supported Asset Types

### 11.1 MVP Asset Types

- Blueprint assets
- AnimMontage assets
- Generic asset metadata operations

### 11.2 MVP Blueprint Scope

Required:

- Blueprint defaults
- Blueprint component templates
- Variable default values
- Common collision settings
- Tags
- Basic object references

Not required for MVP:

- Event Graph node editing
- Function graph node wiring
- Macro graph editing
- Timeline editing
- Construction script graph editing

### 11.3 MVP AnimMontage Scope

Required:

- Basic montage properties
- Blend settings
- Rate scale
- Section inspection
- Notify inspection

Optional in MVP if time permits:

- Add/remove notifies
- Section patching
- Slot track edits

## 12. Create Asset Requirements

The plugin must support asset creation through machine commands.

### 12.1 Required Creation Operations

- Create Blueprint from parent class
- Duplicate Blueprint
- Create AnimMontage
- Duplicate montage

### 12.2 Creation Constraints

- Parent class must be validated.
- Package path must be validated.
- Name collision policy must be explicit.
- Creation must be auditable.

### 12.3 Example Create Request

```json
{
  "command": "create_asset",
  "payload": {
    "asset_type": "Blueprint",
    "package_path": "/Game/AIGenerated",
    "asset_name": "BP_AutoEnemy",
    "parent_class": "/Script/Engine.Character"
  }
}
```

## 13. Modify Asset Requirements

### 13.1 Patch Workflow

Every modification must support this flow:

1. Resolve target asset.
2. Export current supported snapshot.
3. Validate patch against schema and target.
4. Compute preview diff.
5. Optionally return `dry_run` result.
6. If apply requested:
7. Begin transaction.
8. Modify asset.
9. Compile if required.
10. Save if requested.
11. Record audit entry.

### 13.2 Validation Requirements

- Reject invalid asset paths.
- Reject unsupported asset classes.
- Reject unsupported property paths.
- Reject type-incompatible values.
- Reject writes to read-only bridge fields.

### 13.3 Compile and Save Rules

- Blueprint modifications must trigger compile.
- Asset save behavior must be configurable per request.
- Compile result must be included in response and audit.

## 14. Undo, Rollback, and Audit

This system must support both editor undo and persistent rollback.

### 14.1 Editor Undo

Each applied request must be wrapped in a single Unreal transaction whenever running in editor mode.

Requirements:

- One AI request equals one transaction by default.
- User can use editor undo for recent changes.
- Transaction label should include request ID and asset path.

### 14.2 Persistent Audit

Each applied request must write an audit record to disk.

Recommended path:

- `Saved/UnrealAIAudit/`

Recommended format:

- One JSON file per applied request

Required audit fields:

- `audit_id`
- `request_id`
- `timestamp`
- `asset_path`
- `asset_class`
- `operation`
- `user`
- `machine`
- `before_snapshot`
- `after_snapshot`
- `diff`
- `dry_run`
- `compile_result`
- `save_result`
- `status`
- `errors`

### 14.3 Persistent Revert

The plugin must support reverting an asset to a previous audited state.

Recommended revert modes:

- Revert latest audit entry for asset
- Revert specific `audit_id`

Revert must itself generate a new audit entry.

## 15. Safety Requirements

### 15.1 Mandatory Safety Rules

- No direct binary `.uasset` editing
- No internet-exposed service by default
- Local service must bind to loopback only
- Dry-run mode required for patch operations
- Diff preview required before destructive operations in normal mode
- Unsupported patch targets must fail loudly

### 15.2 Destructive Operations

Deletion should not be part of MVP.

If later added, deletion must require:

- Explicit confirmation flag
- Dry-run support
- Audit entry

## 16. UI Requirements

UI is not the primary interface, but a lightweight editor console is still useful.

### 16.1 UI Purpose

- Show service status
- Show recent requests
- Show audit history
- Show asset diff previews
- Trigger manual rollback
- Support manual debug/export/import

### 16.2 UI Non-Goals

- Main editing workflow
- Manual per-asset mandatory selection
- Replacing the machine interface

## 17. Error Handling Requirements

Errors must be machine-readable and human-readable.

Each error should include:

- Code
- Message
- Target asset
- Failing path if applicable
- Recovery hint when possible

Example categories:

- `ASSET_NOT_FOUND`
- `UNSUPPORTED_ASSET_TYPE`
- `INVALID_PATCH_PATH`
- `TYPE_MISMATCH`
- `COMPILE_FAILED`
- `SAVE_FAILED`
- `ROLLBACK_FAILED`

## 18. Performance Requirements

### 18.1 MVP Performance Targets

- Asset listing should return within acceptable editor-interactive times for common project scopes.
- Export of a single supported Blueprint should complete fast enough for iterative AI use.
- Dry-run patch preview should be cheaper than full apply.

### 18.2 Performance Strategies

- Support partial export scopes
- Cache metadata where safe
- Avoid full project rescans per request
- Use structured filtering by path/class

## 19. Security and Access Model

This plugin is intended for local trusted development use.

Required model:

- Local machine only by default
- No remote binding by default
- Optional auth token for local HTTP mode if implemented
- All requests logged

## 20. Recommended MVP Scope

The first truly useful milestone should include:

- Local request execution
- Asset discovery
- Export supported Blueprint JSON
- Apply patch to Blueprint defaults and component template properties
- Collision-related component property editing
- Audit logging
- Editor transaction undo
- Commandlet mode

This MVP is enough to cover the practical user story:

"The AI reads `BP_Hero`, modifies Blueprint defaults or collision-related component settings, and commits the change safely without the human manually editing the asset."

## 21. Deferred Scope

These items should be treated as later phases.

### Phase 2

- Blueprint graph inspection
- Function list export
- Better montage section/notify patching
- Rich diff visualization

### Phase 3

- Blueprint graph patching
- Higher-order refactors across multiple assets
- Batch semantic operations
- Template-driven asset generation workflows

## 22. Example User Stories

### Story A: Edit Blueprint Collision

1. AI requests export of `/Game/ThirdPerson/Blueprints/BP_Hero`
2. Plugin returns JSON including component templates and collision settings
3. AI prepares patch to change capsule collision settings
4. Plugin returns dry-run diff
5. AI confirms apply
6. Plugin applies, compiles, saves, audits
7. User can undo or audit-revert

### Story B: Create New Blueprint

1. AI requests creation of a Blueprint from `Character`
2. Plugin creates package and Blueprint
3. Plugin returns asset path and export JSON
4. AI patches defaults and component settings
5. Plugin compiles and saves

### Story C: Batch Montage Tuning

1. AI lists montages in a folder
2. AI exports selected montages or metadata
3. AI applies patch set to blend properties
4. Plugin audits all changes

## 23. Acceptance Criteria

The MVP is considered complete when the following are true:

- AI can issue a local machine request without the user manually opening target assets.
- Plugin can discover and export supported Blueprint assets to stable JSON.
- Plugin can apply structured patches to Blueprint defaults and component collision-related properties.
- Blueprint changes compile and save successfully.
- Each apply operation is wrapped in an editor transaction.
- Each apply operation generates an audit record.
- A previous audit state can be restored for at least supported Blueprint property changes.
- A lightweight editor console can display request/audit information for debugging.

## 24. Open Design Questions

These must be resolved before implementation starts in earnest.

1. Transport choice for online mode:
   - HTTP/JSON-RPC
   - Named Pipe
   - File queue

2. Audit storage format:
   - Flat JSON files
   - SQLite

3. JSON patch model:
   - RFC6902-like patch
   - Custom structured patch

4. Supported Blueprint export depth in MVP:
   - Defaults only
   - Defaults + components
   - Defaults + components + selected metadata

5. Rollback granularity:
   - Whole asset snapshot
   - Supported sub-tree patch rollback

## 25. Recommended Next Step

Before writing more implementation code, the next deliverable should be a technical design document that defines:

- Transport protocol
- Request/response schema
- Blueprint export schema
- Patch application algorithm
- Audit file schema
- Transaction and rollback strategy

This functional specification should remain the source-of-truth reference for scope and priorities.
