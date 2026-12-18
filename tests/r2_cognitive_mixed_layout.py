"""Exact initialized source and per-trial relocation for the V40 layout matrix.

The common template is created with the original candidate host, not
fabricated SQL. Each trial gets a separate physical owner set. The
template, original native action, and retained derived files stay outside
all timed measurements. No production installation is used.
"""
from contextlib import redirect_stdout
import sys

from r2_cognitive_layout_fixture import install_layout, copy_original_action
from r2_cognitive_compatibility import (
    build, durable_history, native_owner_case, native_owner_history,
    native_snapshot, store_snapshot, preserve_history,
)
from r2_cognitive_native_installation_receipt import native_installation_receipt
from r2_cognitive_native_conversation_receipt import native_conversation_receipt, require_complete_archive
from r2_cognitive_restore_layout import digest


def prepare_template(root, url, args):
    # Local import avoids a dependency cycle: the original restore driver
    # uses the existing mixed driver's native writer and shutdown helpers.
    import r2_offline_conversation_integration as fixture
    from r2_cognitive_restore_runtime import audit, canonical_paths, sealed_source_digests, source_case
    base = root / "common-source"
    base.mkdir()
    # The pinned workload wrapper expects stdout to contain only JSON.
    with redirect_stdout(sys.stderr):
        binary = build(fixture.REPO, base, "source-on", True, False)
        pending = source_case(binary, base, url, 600)
    workspace = base / "workspace"
    rows, generation = native_snapshot(workspace)
    conversations = native_conversation_receipt(workspace)
    require_complete_archive(conversations, rows, "mixed-layout/common-source")
    before = sealed_source_digests(workspace)
    source = base / "sealed"
    detached = base / "detached"
    audit.create_snapshot_set(workspace / "R2", source,
                              gameboy_root=workspace / "Devices/GameBoyAdvance",
                              cognitive_paths=canonical_paths(workspace))
    manifest = audit.verify_snapshot_manifest(source)
    assert manifest["status"] == "verified"
    restored = audit.restore_snapshot_set(source, detached)
    assert restored["status"] == "restored" and not restored["activated"]
    assert restored["cognitive_handoffs"]["status"] == "checked"
    assert audit.verify_snapshot_manifest(detached) == manifest
    action = native_owner_case("detached-restore")[1]
    receipt = {"manifest_sha256": manifest["manifest_sha256"],
               "source_binary_sha256": digest(binary), "pending_ids": sorted(pending),
               "initial_native_rows": len(rows), "native_generation": generation.hex(),
               "native_conversations": conversations,
               "native_installation": native_installation_receipt(workspace),
               "original_action_sha256": digest(workspace / action)}
    template = {"sealed": source, "detached": detached, "workspace": workspace,
                "manifest": manifest, "source_bytes": before, "rows": rows,
                "generation": generation, "pending": pending, "action": action,
                "stores": store_snapshot(workspace), "history": durable_history(workspace),
                "owners": native_owner_history(workspace), "receipt": receipt}
    verify_template(template)
    return template


def verify_template(template):
    from r2_cognitive_restore_runtime import audit, sealed_source_digests
    assert audit.verify_snapshot_manifest(template["sealed"]) == template["manifest"]
    assert audit.verify_snapshot_manifest(template["detached"]) == template["manifest"]
    assert sealed_source_digests(template["workspace"]) == template["source_bytes"]
    assert digest(template["workspace"] / template["action"]) == template["receipt"]["original_action_sha256"]


def install_trial(base, template, layout):
    workspace = base / "workspace"
    workspace.rmdir()  # compile_core created this empty directory; do not remove data.
    verify_template(template)
    flags = install_layout(template["detached"], workspace, template["manifest"], layout, base)
    copy_original_action(template["workspace"], workspace, template["action"])
    assert native_snapshot(workspace) == (template["rows"], template["generation"])
    assert native_conversation_receipt(workspace) == template["receipt"]["native_conversations"]
    assert native_owner_history(workspace) == template["owners"]
    installed = native_installation_receipt(workspace)
    original = template["receipt"]["native_installation"]
    assert installed["initialized"]["sha256"] == original["initialized"]["sha256"]
    for name, owner in original["owners"].items():
        other = installed["owners"][name]
        assert other["identity"] != owner["identity"]
        for field in ("required_table", "generation", "schema_sha256", "application_id", "user_version"):
            assert other[field] == owner[field], (name, field)
    stores = store_snapshot(workspace, **flags)
    if layout == "disabled":
        assert not stores
    else:
        assert stores == template["stores"]
        assert durable_history(workspace, **flags) == template["history"]
    verify_template(template)
    return installed
