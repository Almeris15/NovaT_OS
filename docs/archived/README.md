# Clearing the Archive

Files in this directory are historical. They are kept for context only.

Do not cite them as current requirements, scope, or status. In particular:

- `IMPROVEMENT_PLAN.md` and `IMPROVEMENT_PLAN_NO_RETRO.md` describe a pre-restructure
  plan that conflicts with the committed scope (UEFI-only, Rust migration, Secure
  Boot as an immediate critical item, capability API, and writable Btrfs priorities).
- `PROJECT_STATUS.md`, `QUICK_START.md`, `USER_MODE_GUIDE.md`, `IMPLEMENTATION.md`,
  `DEPLOYMENT.md`, `BTRFS_IMPLEMENTATION.md`, `BTRFS_QUICK_REFERENCE.md`, and
  `RUST_MIGRATION_PLAN.md` predate the current documentation layout.

Current documents:

- [../ROADMAP.md](../ROADMAP.md) — committed scope, tracks, release gates, decisions.
- [../STATUS_MATRIX.md](../STATUS_MATRIX.md) — implemented/initialized/tested evidence.
- [../reference/](../reference/) — boot contract, user mode, drivers, Btrfs format,
  debugging, musl porting, hardware matrix.
