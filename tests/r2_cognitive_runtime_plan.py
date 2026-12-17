"""Explicit execution plan for detached cognitive C fixtures.

A C entry point requiring a prepared database is not a standalone test.
Every discovered C fixture must be covered by a job or an explicit
revision-pinned archive driver. Every prepared Python driver must have
an owner. Unknown argument contracts fail closed.
"""
from dataclasses import dataclass
from pathlib import Path
import re


@dataclass(frozen=True)
class Job:
    name: str
    mode: str
    sources: tuple[str, ...]
    driver: str | None = None
    arguments: tuple[str, ...] = ()


def prepared(name):
    return f"cognitive_prepared_{name}_runtime"


AUX = prepared("aux_binding")
FORMATION = prepared("formation")
SEED = "cognitive_extended_semantic_runtime"
BOUNDED = "cognitive_knowledge_learning_runtime"
CUMULATIVE = "cognitive_expanded_adoption_runtime"
SINGLE = "cognitive_single_file_binding_runtime"
PREPARE = "cognitive_single_file_prepare"
REPLAY = prepared("knowledge_replay")
NATIVE_RECEIPT = "native_provision_receipt_runtime"
NATIVE_RECEIPT_DRIVER = "r2_cognitive_native_installation_receipt_test.py"
DATABASE_PAIRS = frozenset(("cognitive_lineage_values_runtime",
    "cognitive_persisted_enum_values_runtime", prepared("ack_values"),
    prepared("formation_ack_values"), prepared("rollback_fault")))
OPTIONAL_ARGUMENTS = frozenset((SEED, BOUNDED, CUMULATIVE, "cognitive_consolidation_mixed_runtime"))
# These helpers require a revision-pinned archive, not merely a disposable
# empty directory or one prepared SQLite role. Do not execute them with the
# no-argument component runner or silently count them as covered by it.
ARCHIVED_COMPONENTS = {
    "cognitive_partial_install_runtime": "r2_cognitive_compatibility.py",
    "cognitive_matched_reasoning_runtime": "r2_cognitive_matched_reasoning.py",
    "cognitive_mixed_seed_witness_runtime": "r2_cognitive_mixed_adoption_matrix.py",
}
ARCHIVED_HOST_DRIVERS = frozenset(("r2_cognitive_prepared_host_runtime.py",))


def archive_owners(root: Path):
    tests = root / "tests"
    for driver in (*ARCHIVED_COMPONENTS.values(), *ARCHIVED_HOST_DRIVERS):
        if not (tests / driver).is_file():
            raise ValueError(f"missing archived fixture driver: {driver}")
    for name, driver in ARCHIVED_COMPONENTS.items():
        source = tests / (name + ".c")
        if not source.is_file() or source.name not in (tests / driver).read_text(encoding="utf-8"):
            raise ValueError(f"archived fixture ownership differs: {name} -> {driver}")
    return dict(ARCHIVED_COMPONENTS)



def python_job(name, *arguments, dependencies=(), first=None):
    primary = prepared(name)
    first = primary if first is None else first
    return Job(primary, "python", (first, *dependencies),
               f"r2_{primary}.py", ("@" + first, *arguments))


def prepared_jobs():
    jobs = []
    for name in ("apply", "cut", "delivery", "evidence", "formation_input",
                 "formation", "group", "native_evidence", "native_open",
                 "open", "queue_ack", "reasoning_basis", "role", "source", "write"):
        jobs.append(python_job(name))
    for name in ("aux_binding", "cue_repair", "cue", "formation_lane"):
        jobs.append(python_job(name, "@" + FORMATION, dependencies=(FORMATION,)))
    for name in ("consolidation_ack", "consolidation_lane", "consolidation",
                 "reasoning_ack", "reasoning_visit", "turn_feed", "workspace_delivery"):
        jobs.append(python_job(name, "@" + AUX, "@" + FORMATION, dependencies=(AUX, FORMATION)))
    for name in ("extended_build", "extended_lane", "extended_transfer",
                 "maintenance", "reasoning", "scheduler"):
        jobs.append(python_job(name, "--seed-builder", "@" + SEED, dependencies=(SEED,)))
    jobs.append(python_job("turn_admission", "@" + AUX, "@" + FORMATION,
                           "@" + prepared("consolidation_lane"),
                           dependencies=(AUX, FORMATION, prepared("consolidation_lane"))))
    jobs.append(python_job("knowledge_lane", "--bounded-seed", "@" + BOUNDED,
                           "--cumulative-seed", "@" + CUMULATIVE,
                           "--replay-binary", "@" + REPLAY,
                           dependencies=(BOUNDED, CUMULATIVE, REPLAY)))
    jobs.append(python_job("set_checkpoint", "--seed-builder", "@" + SEED,
                           "--extended-binary", "@" + prepared("extended_lane"),
                           dependencies=(SEED, prepared("extended_lane")), first=AUX))
    jobs.append(Job(NATIVE_RECEIPT, "python", (NATIVE_RECEIPT,), NATIVE_RECEIPT_DRIVER,
                    ("--binary", "@" + NATIVE_RECEIPT)))
    jobs.append(Job("cognitive_group_receipt_cross_language", "python", (prepared("cut"),),
                    "r2_cognitive_group_receipt_cross_language.py", ("@" + prepared("cut"),)))
    name = prepared("classification")
    jobs.append(Job(name, "classification", (name, SEED), f"r2_{name}.py"))
    return jobs


def fixture_plan(root: Path):
    tests = root / "tests"
    fixtures = {path.stem: path for path in
                (*tests.glob("cognitive_*runtime.c"), *tests.glob("native_provision*runtime.c"))}
    if not fixtures:
        raise ValueError("no cognitive runtime fixtures found")
    external = archive_owners(root)
    jobs = prepared_jobs()
    jobs.append(Job(SINGLE, "single-file", (SINGLE, PREPARE, SEED, BOUNDED, CUMULATIVE)))
    registered_drivers = {job.driver for job in jobs if job.driver}
    found_drivers = {path.name for path in tests.glob("r2_cognitive_prepared_*runtime.py")}
    found_drivers.update(path.name for path in tests.glob("r2_cognitive_group_receipt_cross_language.py"))
    found_drivers.update(path.name for path in tests.glob(NATIVE_RECEIPT_DRIVER))
    found_drivers.difference_update(ARCHIVED_HOST_DRIVERS)
    if registered_drivers != found_drivers:
        raise ValueError(f"prepared driver inventory differs: missing={sorted(registered_drivers-found_drivers)}, "
                         f"unregistered={sorted(found_drivers-registered_drivers)}")
    # Only a primary execution job (or the dedicated replay dependency)
    # consumes a fixture. Ordinary dependencies retain their own tests.
    covered = {job.name for job in jobs} | {REPLAY} | set(external)
    for name in sorted(set(fixtures) - covered):
        if name in DATABASE_PAIRS:
            mode = "database-pair"
        elif name == "cognitive_consolidation_mixed_runtime":
            mode = "mixed"
        elif name in OPTIONAL_ARGUMENTS or re.search(r"(?m)^int main\s*\(\s*void\s*\)", fixtures[name].read_text()):
            mode = "direct"
        else:
            raise ValueError(f"unregistered C fixture argument contract: {name}")
        jobs.append(Job(name, mode, (name,)))
    if len({job.name for job in jobs}) != len(jobs):
        raise ValueError("duplicate cognitive job name")
    for job in jobs:
        if not job.sources or any(not (tests / f"{source}.c").is_file() for source in job.sources):
            raise ValueError(f"missing C fixture dependency: {job.name}")
        if job.driver and not (tests / job.driver).is_file():
            raise ValueError(f"missing prepared driver: {job.name}")
        if any(arg[1:] not in job.sources for arg in job.arguments if arg.startswith("@")):
            raise ValueError(f"unbound C argument: {job.name}")
    component_sources = {name for job in jobs for name in job.sources if name != PREPARE}
    if component_sources.intersection(external) or set(fixtures) != component_sources | set(external):
        raise ValueError("C fixture coverage differs from discovered inventory")
    return sorted(jobs, key=lambda job: job.name)


def select_jobs(jobs, names):
    if not names:
        return jobs
    known = {job.name for job in jobs}
    external = set(names).intersection(ARCHIVED_COMPONENTS)
    if external:
        owners = ", ".join(f"{name} -> {ARCHIVED_COMPONENTS[name]}" for name in sorted(external))
        raise ValueError(f"revision-pinned archive driver required: {owners}")
    if set(names) - known:
        raise ValueError(f"unknown cognitive jobs: {sorted(set(names)-known)}")
    return [job for job in jobs if job.name in names]
