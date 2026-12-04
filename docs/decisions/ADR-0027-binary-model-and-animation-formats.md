# ADR-0027: Binary model and animation files, readable through --dump

**Status:** accepted (Stage 7, 2026-12-03)

**Context.**
- Models (`.bqmodel`) and clips (`.bqanim`) are new in Stage 7. Stamps and data are JSON.
- The project owner chose binary for models and clips, kept in Git LFS like textures.
- Binary files can't be reviewed as diffs in a pull request.

**Decision.**
- **Formats:** little-endian, versioned, `BQMD` and `BQAN` (layouts in [SCHEMAS.md](../SCHEMAS.md)).
  They are the runtime form: the client reads them as they are and the Cooker packs them unchanged.
- **Strict readers** in Shared (`bq/model`) refuse a bad file and say why: wrong magic, a newer
  version, truncation, trailing bytes, or a broken rule (parent-first order, unique names, unit
  quaternions, sorted keys, ...). The writer is deterministic, so a read and write gives the same
  bytes.
- **Readable form:** `Editor --dump FILE` (and `dumpAssetJson`) prints either file as JSON for
  review.
- **Stamps stay text** (ADR-0008); the Stamp Builder switches a stamp to a `.bqstamp` body above
  32,768 voxels.

**Consequences.**
- Fast, small loads with no parsing step, and no format conversion between Editor and game.
- Reviewers need `--dump` to see what changed; merges of the same model by two people need the
  Editor, not a text merge.
- A format change bumps the version; older readers refuse newer files instead of misreading them.
