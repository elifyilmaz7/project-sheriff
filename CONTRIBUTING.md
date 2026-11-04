# Contributing to Project SHERIFF

Welcome to Vanguard Systems' shared project repository.

## Suggested workflow

1. Pick an issue or agree on a task with the relevant module team.
2. Create a descriptive branch (examples: `feature/target-detection`, `docs/architecture-update`, `fix/telemetry-parser`).
3. Keep changes focused on one task.
4. Document new setup steps, dependencies, and interfaces in the relevant README.
5. Open a pull request describing **what changed**, **why**, and **how it was tested**.
6. Ask another teammate to review before merging.

These are suggested contribution practices; the team can adapt them.

## Pull request checklist

- [ ] Change has a clear purpose
- [ ] Relevant module documentation updated
- [ ] Tests included or test limitations described
- [ ] No passwords, API keys, or personal credentials committed
- [ ] Integration impact communicated to affected modules

## Shared interface changes

Before changing telemetry fields, message formats, commands, or API routes, discuss the change with Communication, Server, Control, and Visualization contributors and update [`docs/integration.md`](docs/integration.md).
