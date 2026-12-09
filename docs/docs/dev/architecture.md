---
sidebar_position: 4
---

# Target Architecture

## Status and Scope

This document is an idea-stage proposal for discussion. It describes the current
component boundaries and a possible target architecture for graph editing, C++
generation, Clang-based source import, compilation, and execution. It does not
authorize implementation or select algorithms; each selected algorithm should
receive its own issue after team review.

The target deliberately has **no shared Nebula IR**. Nebula's graph remains the
editable application model. Clang's AST is used as a temporary import model and
is translated directly into Nebula graph nodes. It is not exposed as the
editor's persistent model. Code generation remains graph-to-source and should
follow the existing [code generation algorithm](./codegen-algorithm.md), rather
than introducing a second generation design here.

The active repository describes C++ generation. Clang must therefore be
configured for the supported C++ language mode. C11 import, if still required,
needs an explicit language-profile decision; C and C++ must not be treated as
interchangeable modes.

No Clang or refactoring ADR files were found in the current developer-docs tree
when this proposal was drafted. Before approval, link the canonical ADRs and
check this proposal against their accepted decisions. This document does not
claim that the proposal has been presented or approved by the team.

## Component Diagram

Solid arrows show current relationships or proposed runtime calls. Dashed arrows
show future integrations that are not established as current repository
behavior.

```mermaid
flowchart LR
    subgraph Current[Current application boundaries]
        Editor[Editor / Application]
        Core[Core / Graph, Node, Connection]
        Catalog[NodeCatalog]
        Modules[Loadable modules and capabilities]
        Render[Render / canvas, camera, renderer]
        Config[Configuration]
        Project[Nebula project files]

        Editor --> Core
        Editor --> Catalog
        Editor --> Modules
        Catalog --> Modules
        Render --> Editor
        Editor --> Config
        Editor --> Project
    end

    subgraph Target[Proposed target integrations]
        Codegen[Graph code generation]
        Clang[Clang parser and AST importer]
        Build[Compiler process]
        Sandbox[nsjail execution sandbox]
        I18n[Internationalization]
        CfgFuture[Compiler, sandbox and locale settings]

        Core --> Codegen
        Codegen --> Build
        Build --> Sandbox
        Clang -. AST to graph adapter .-> Core
        Modules -. C++ import/export capabilities .-> Clang
        CfgFuture -. policies .-> Build
        CfgFuture -. policies .-> Sandbox
        CfgFuture -. locale .-> I18n
        I18n -. translated labels .-> Editor
        I18n -. translated labels .-> Render
    end
```

The diagram is a target boundary, not a claim that code generation, Clang import,
nsjail, or internationalization are currently wired into the application.

## Component Responsibilities and Interfaces

| Component | Status | Role | Dependencies | Main interfaces / boundary |
| --- | --- | --- | --- | --- |
| `core` | Current | Owns the generic graph, node instances, pins, properties, and connections. It should remain unaware of Clang, rendering, and process execution. | C++ standard library; graph exceptions | `core::Graph`, `core::Node`, `core::Connection`, `core::DataType` |
| `modules` | Current; importer/exporter behavior varies by module | Supplies node/type definitions and optional behavior for its language or domain. The C++ module owns the mapping between its node semantics and C++ constructs. | `core`; optional third-party libraries such as Clang for a future importer | `IModule`, `INodeListCapability`, `ITypeListCapability`, optional `IImporterCapability`, `IExporterCapability`, validation and renderer capabilities |
| `node_catalog` | Current | Provides the editor and conversion adapters a facade for discovering registered node definitions without exposing module loading details. | `core::ModuleLoader`, node/type capabilities | `core::NodeCatalog::Update`, `GetNodes`, `GetNode` |
| `editor` | Current | Coordinates graph lifetime and edits, actions, module loading, project I/O, configuration, and user-facing diagnostics. It invokes generation, import, build, and run services through explicit boundaries. | `core`, `node_catalog`, `render`, project/configuration services, modules | `editor::Application`, action commands, project document APIs, importer/exporter capability calls |
| `render` | Current | Displays the graph and handles canvas interaction. It consumes graph-facing data and renderer capabilities; it must not depend on Clang, code generation, or sandbox internals. | Editor UI/canvas contracts, graph view data, `utils`/raylib wrapper | `render::Renderer`, `FrameCallbacks`, `editor::ui::NodeCanvas` |
| `codegen` | Existing algorithm documented; integration is target work | Validates and traverses a graph, then emits readable C++ source. Node/module-specific syntax stays behind exporter/module boundaries where practical. | Graph, node/type metadata, validation, output/file service | Existing exporter capability and graph export path; generation details in [`codegen-algorithm.md`](./codegen-algorithm.md) |
| Clang import | Proposed | Parses source using the selected language mode, exposes diagnostics and source ranges, and visits supported AST constructs to create graph nodes and connections directly. No Nebula IR is introduced. | Clang LibTooling or an equivalent supported Clang frontend; C++ module node/type definitions | Import service/capability; AST visitor; source-manager and diagnostic boundary; AST-to-graph adapter |
| Compiler/build service | Proposed | Compiles generated source with an explicit compiler, language standard, arguments, working directory, and output location. Compilation is a separate step from code generation. | Compiler executable (Clang is the initial candidate), configuration, filesystem/process service | Build request/result with exit status, diagnostics, output paths, and cancellation/status reporting |
| `nsjail` sandbox | Proposed; platform support unresolved | Runs compilation and/or generated executables with resource and filesystem restrictions. It is a process boundary, not part of graph semantics or rendering. | nsjail on supported Linux hosts; host OS facilities; sandbox policy | Runner request/result; resource limits, allowed paths, network policy, timeout, exit status, captured output |
| `i18n` | Proposed | Resolves UI message identifiers to localized strings. Translation must not alter node identity, serialized graph semantics, generated identifiers, or compiler diagnostics. | Locale catalogs and configuration; editor/render presentation | Translation lookup by stable message key and locale; fallback policy |
| `config` | Current, minimal; proposed expansion | Currently selects the module folder. The target may additionally select language profile, compiler, build flags, sandbox policy, and UI locale. Secrets and unrestricted shell fragments should not be stored in project configuration. | Filesystem and configuration parser; future build/sandbox/i18n services | `editor::Configuration::Load`; validated settings passed as typed requests |

### Dependency Rules

- `core` stays independent of `editor`, `render`, Clang, compiler processes, and
  sandbox implementation.
- `render` presents the graph; it does not parse source or launch processes.
- Clang-specific types and object lifetimes stay inside the C++ import module.
  The editor receives a Nebula graph plus diagnostics and source metadata, not
  Clang AST pointers.
- The AST is temporary. The graph is the only editable semantic representation
  in this proposal; source text/ranges and visual layout are metadata, not a
  shared IR.
- Code generation, compilation, and execution are separate services so each can
  report its own errors and timing.
- Sandbox policy is enforced at process launch. UI validation alone is not a
  security boundary.

## Data Flows

### Graph to Code, Compilation, and Execution

```mermaid
sequenceDiagram
    participant User
    participant Editor
    participant Graph as Core Graph
    participant Catalog as NodeCatalog / Modules
    participant Gen as Code Generator
    participant Build as Build Service
    participant Jail as nsjail Runner

    User->>Editor: Build or run request
    Editor->>Graph: Read graph snapshot
    Editor->>Catalog: Resolve node/type metadata and exporter capabilities
    Editor->>Gen: Generate source from graph
    Gen->>Graph: Validate structure and dependencies
    Gen->>Catalog: Resolve node behavior and type support
    Gen-->>Editor: Source text or structured generation diagnostics
    Editor->>Build: Compile source with selected profile/options
    Build->>Jail: Launch compiler under policy
    Jail-->>Build: Compiler status, diagnostics, artifacts
    Build-->>Editor: Build result
    Editor->>Jail: Run selected artifact under runtime policy
    Jail-->>Editor: Exit status, stdout/stderr, timeout/resource result
    Editor-->>User: Report generation, build, and execution results
```

The generator should follow the established validation, dependency ordering,
control-flow emission, and file-export description in
[`codegen-algorithm.md`](./codegen-algorithm.md). The target build flow adds
compiler and runner boundaries; it does not replace that algorithm.

### Code to Graph (Direct Clang AST Mapping)

```mermaid
sequenceDiagram
    participant User
    participant Editor
    participant Import as C++ Import Service
    participant Clang as Clang Frontend / AST
    participant Catalog as NodeCatalog / C++ Module
    participant Graph as Temporary Nebula Graph

    User->>Editor: Import source and compilation profile
    Editor->>Import: Source, language mode, include paths, defines
    Import->>Clang: Parse translation unit
    Clang-->>Import: AST, source ranges, diagnostics
    Import->>Catalog: Resolve supported C++ node/type mappings
    loop Supported declarations and statements
        Import->>Graph: Create mapped nodes and set properties
        Import->>Graph: Connect data/control pins
    end
    Import-->>Editor: Graph candidate, source metadata, diagnostics
    Editor->>Editor: Validate candidate and present unsupported constructs
    Editor-->>User: Commit graph or show actionable import diagnostics
```

The import should build a candidate graph and only replace the current graph
after validation or explicit user confirmation. AST node identity is temporary;
source locations and stable import identifiers, if needed, must be copied into
module-owned metadata rather than retaining pointers into a destroyed AST.
Unsupported syntax must produce a diagnostic. An opaque-source node is an
optional policy requiring a concrete node representation and source-retention
contract; it must not be assumed to exist.

### Runtime and Configuration Boundaries

```mermaid
flowchart LR
    Config[Typed configuration] --> Profile[Language / include / define profile]
    Profile --> Clang[Clang import frontend]
    Profile --> Build[Compiler process]
    Config --> Policy[Sandbox policy]
    Build --> Compiled[Executable artifact]
    Policy --> CompileJail[Compilation sandbox]
    Policy --> RunJail[Execution sandbox]
    CompileJail --> Build
    Compiled --> RunJail
    Catalog[Module configuration] --> Editor[Editor]
    Locale[Locale setting] --> I18n[Translation lookup]
    I18n --> Editor
```

Compilation and execution should have independently configurable limits. The
compiler may need temporary source/output directories and read-only toolchain
paths; the generated program should receive only the files and capabilities it
needs. nsjail is Linux-specific, so the Windows development environment needs a
separate supported runner strategy or an explicitly reduced feature set.

## Algorithm Leads

These are estimates for design discussion, not measured Nebula performance.
`V` is the number of graph nodes, `E` the number of graph connections, `A` the
number of Clang AST nodes visited, `P` the number of pins, and `C` the number of
type constraints. Priorities are provisional: P0 is required for a usable first
end-to-end flow, P1 is high value, and P2 can follow after the foundations.

| Lead | Problem | Candidate approach | Estimated complexity | Priority |
| --- | --- | --- | --- | --- |
| Graph-to-code generation | Emit valid, deterministic, readable C++ while preserving graph dependencies and control-flow scope. | Keep the current graph validation, topological ordering, and targeted statement/expression emission approach. This document intentionally does not restate its node-by-node algorithm; see [`codegen-algorithm.md`](./codegen-algorithm.md). | Validation/order `O(V + E)` for graph traversal; emission `O(V + E + S)`, where `S` is output size, excluding node-specific work. | P0 |
| Code-to-graph import via Clang | Convert supported C++ syntax into Nebula nodes without losing scopes, types, control flow, or silently dropping unsupported syntax. | Parse using the same compile profile as the project; traverse declarations/statements/expressions; map supported AST kinds directly to module nodes; attach source ranges/diagnostics; reject or explicitly preserve unsupported constructs. | `O(A + M)` time and `O(A + G)` peak memory for AST size `A`, mapping work `M`, and resulting graph size `G`; Clang parsing constants depend on headers and compile options. | P0 |
| Type inference and pin propagation | Keep pin types consistent as connections and node properties change, while finding incompatible or unresolved types. | Express node behavior as type constraints; use a worklist to propagate changes only to affected neighboring pins; use canonical type identities rather than assuming module-local numeric IDs are globally comparable. | Equality constraints can approach `O((P + C) α(P))` with disjoint-set union; general constraints are worklist-dependent and may require repeated propagation. | P0 |
| Automatic node layout | Place imported or newly generated graph nodes so dependencies and control-flow structure are readable. | Build a directed dependency graph, assign layers (Sugiyama-style), insert dummy vertices for long edges, then use crossing-reduction sweeps and coordinate assignment. Keep manual positions authoritative after user edits. | Layering is typically `O(V + E)`; crossing reduction is heuristic and can dominate, roughly `O(s × E)` per sweep for `s` sweeps after dummy-node expansion; worst-case crossing minimization is intractable. | P2 |
| Incremental cycle detection | Prevent a newly added data/control connection from creating an invalid cycle without recomputing all graph properties unnecessarily. | Start with a correctness-first reachability check for a proposed edge, then cache affected regions or use a dynamic topological order if profiling shows a need. Preserve the existing full validation as a consistency check. | Initial edge check `O(V + E)` worst case; dynamic ordering can reduce typical work but has more complex update costs and memory. | P1 |
| Graph diff and merge | Explain changes between saved/imported graphs and support merging edits without overwriting unrelated work. | Compare stable node/connection identities and semantic properties; classify add/remove/update operations; detect same-entity conflicting edits and surface them for user resolution. Avoid treating layout-only changes as semantic conflicts. | `O((V + E) log(V + E))` with sorted stable IDs, or expected `O(V + E)` with hash indexing; conflict resolution is user- and policy-dependent. | P1 |
| Undo/redo | Reverse user actions reliably while keeping graph invariants and selection/layout state coherent. | Use a command/action history with explicit apply/revert operations; group related edits into transactions; store only deltas where practical and keep a bounded history. | `O(Δ)` apply/revert for an edit affecting `Δ` entities; memory `O(ΣΔ)` across retained history, before snapshot/checkpoint optimizations. | P1 |

No algorithm in this table is approved for implementation. Each selected lead
should be split into an issue with scope, acceptance tests, owner, and measured
baseline where applicable.

## Open Questions

1. Is the first supported language profile C++ only, or must C11 import remain a
   first-release requirement? Which standard and compiler flags define it?
2. Where are the accepted Clang and refactoring ADRs stored, and do they require
   source-preserving rewrites, full-file generation, or both?
3. Which Clang integration is distributable for supported platforms: LibTooling,
   a Clang executable-based frontend, or both? How will versions be pinned?
4. Which C++ constructs map to native nodes in the first import subset? What is
   the explicit refusal/opaque-source policy for macros, templates, overloads,
   lambdas, and unsupported statements?
5. How will source text, compile commands, source ranges, comments, and macro
   provenance be retained across project save/load without retaining AST
   pointers?
6. Do module-local `DataType` identifiers need a canonical cross-module type
   identity for inference, import, and connection validation?
7. Should imported graphs be committed only when every construct is supported,
   or may the user accept a partial graph with diagnostics?
8. Which compiler/build profiles and include paths are trusted, and how are
   project-supplied flags prevented from escaping the build policy?
9. Is nsjail required on Linux only? What is the approved sandbox approach for
   Windows development and other supported operating systems?
10. Is compilation sandboxed, execution sandboxed, or both? Which filesystem,
    network, process, memory, CPU, and timeout limits are required?
11. Which locales are required, where are translation catalogs maintained, and
    how should missing translations fall back?
12. Which graph identities remain stable across import, save/load, duplication,
    diff/merge, and undo/redo?
13. What are the acceptance corpus, performance targets, and diagnostics
    expectations for the first import and execution milestone?

## Team Review and Follow-up

**Review status:** proposed; team presentation and approval are pending.

At the one-hour brainstorming session, confirm the language scope, supported
platforms, unsupported-syntax policy, and priority order. For every algorithm
the team selects, create a separate issue and record its issue link and owner
below. Do not treat this proposal as implementation authorization.

| Algorithm lead | Meeting decision | Issue | Owner |
| --- | --- | --- | --- |
| Graph-to-code generation | Pending | To be created if selected | Pending |
| Clang AST import | Pending | To be created if selected | Pending |
| Type inference and pin propagation | Pending | To be created if selected | Pending |
| Automatic node layout | Pending | To be created if selected | Pending |
| Incremental cycle detection | Pending | To be created if selected | Pending |
| Graph diff and merge | Pending | To be created if selected | Pending |
| Undo/redo | Pending | To be created if selected | Pending |