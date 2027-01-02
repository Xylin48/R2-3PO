# G08 controlled storage-placement contrast — terminal, 2027-01-02

## Authority and design

Original source 46eae71a4760a7daeb4e247af809fb5140ec6532, scheduler blob 73d276b52fa0f67b95545457ebc65bd829182c1d. Same worker, binary, fixed active workspace path, original retained later-cut input (52/46, checkpoint 101, current head/applied/ACK 9646). ABBA: disk-a, memory-a, memory-b, disk-b. Fresh copy of exact original workspace before each arm. Only disposable workspace placement changed (ext4 vs tmpfs); executable and logs remained on disk. Five native WAL and four derived DELETE journals retained, SQL synchronous FULL retained. No change to source, production topology, scheduler, credits, pause policy, four-second model interval, journal policy or durability contract. tmpfs is a volatile diagnostic control, not a qualified durable store or deployment suggestion. Three receipts or original diagnostic 120-second visibility bound, not original 900-second qualification.

Runner ae0501049d81e2d4164ff5b0fb01420f7edb2fb1; strict reader 236b53dc6bcf7aca1f9ecea99789e5fc8f8f9aab; launch 6cb4ba1739bdf11747926be80890bdec2d97f42e. Run 53295097684 / producer 165047996859; raw ZIP artifact 18464698268 (23039792 bytes, 140 entries), SHA256 eeb0da30599c97fb99f9aebdc7d31a0d91300130f7dad698fdecdbd5fcd98f08. All four executable hashes beebcfef2e1e10554451dc809e1d0eda24a6f10537785e81612961defe5a5144. Worker AMD EPYC 9V74, Azure Linux 7.0.0-1020, SQLite 3.45.1; disk /dev/nvme0n1p1 ext4 rw,relatime,discard,journal_async_commit,nobarrier,errors=remount-ro,commit=30,data=writeback; memory tmpfs 256MB. Same worker does not imply identical external load or physical-media durability guarantees.

## Actual outcomes and independent readback

| Arm | Receipt 1 visible s | Receipt 2 visible s | Receipt 3 visible s | End counts | End checkpoint | End current head/applied/ACK |
|---|---:|---:|---:|---|---:|---:|
| disk-a |25.886360006|63.196797582|82.441955182|52/49|104|10266|
| memory-a |17.712998316|32.892096045|48.064729805|52/49|104|10266|
| memory-b |18.214647118|33.134248574|48.308654616|52/49|104|10266|
| disk-b |49.887287905|112.885182808|not visible within bound|52/48|103|10100|

All four native exits 0, no ASan/UBSan diagnostic. All 36 DB integrity and FK pairs pass. Matching native tuples for complete arms (101,47,65,1,1), (102,48,66,1,1), (103,49,67,1,1); disk-b only first two. Effective requests and responses match across the common prefix; complete end projection identical digest 62255d75276d4231e1ab0f42313603da0cc3451c22dad9b51d7350f614c8a0e1; disk-b current digest 4835948dc2b0cc2185886577fb1b5a0553f324c0184067cc21d0a246f78eaf47. Independent native current rows verified. Disk-b last sample 119.767221386s; final unmatched requested sleep following final slice is not counted as actual sleep.

Strict independent reader 165050322503 failed expected three-receipt endpoint at disk-b; other three verified. Retained raw and failure at 979156810307f455cdec169ada29732aa685a567, placement-53295097684-1. Do not rerun or replace incomplete result. Separate read-only common-prefix reader 672fe8b4690ae8c0dbc0fdd9ad1e3b77c8033a65, launch b7ecba7256c5815802ae0e7789b1f60acc6f460a, run 53296217801/job 165051538385 SUCCESS, retained fb67d4a984f0037efbae574e71e5430299304d65; censored-53295097684-53296217801-1/placement-censored-readback.json blob 0bbbb36143ff86d8271905f4320f201d191419f8. verification_failures={}, common_two_effective_requests=true, common_two_responses=true, complete_final_projection=true, full_endpoint_success=false. Local direct ZIP, CRC, binary, DB and VFS readback agrees.

## Common two-receipt prefix (seconds, disjoint elapsed costs)

| Arm | Dispatches | Dispatch CPU | Dispatch wall | xSync calls | xSync off-CPU (nested in dispatch) | Actual sleep | End visibility |
|---|---:|---:|---:|---:|---:|---:|---:|
|disk-a|449|5.859170577|10.808683666|2442|4.789676105|49.573439197|63.196797582|
|memory-a|452|5.611906915|5.616480639|2451|0.001918562|25.731172370|32.892096045|
|memory-b|452|5.676062538|5.680598028|2451|0.001934887|25.874835426|33.134248574|
|disk-b|449|5.850253144|24.658975880|2430|17.931267774|84.190418535|112.885182808|

Mean disk vs memory visibility 88.040990195 vs 33.0131723095s (62.50% reduction in volatile control). Difference 55.0278178855s = 41.078924968s actual sleep + 12.0852904395s dispatch wall + 1.863602478s residual. Mean dispatch CPU difference 0.210727134s. Sync wait nested in dispatch, not additive. Mean sync off-CPU 11.3604719395 vs 0.0019267245s. Same effective work prefix, almost equal dispatch CPU and sync counts, very different wait. Strong evidence of storage-placement sensitivity and scheduler pause amplification, not proof of universal physical cause or a production repair.

Full observations (different endpoints, not matched): disk-a 3609 sync calls median .111465ms, p99 35.212271ms, max226.265007ms,29 >50ms. memory-a/b 3621 each, p99 .014441/.014812ms, max .036013/.091505ms, zero >50ms. disk-b 2655, median .133507ms, p99 183.442812ms, max765.696928ms,110 >50ms. Disk-a/disk-b role sync off-CPU (seconds): episodic 3.495607846/11.080490121; knowledge1.304000980/5.266067535; queue .330082350/1.709896269; workspace .155255199/1.241414588. No observed sync failures; SQLITE_BUSY xLock returns 2/4/4/4, not commit failure, not demonstrated lock timeout. 522 is expected rollback journal short-read, not actual read corruption. No dropped VFS events.

## Interpretation and next assignment

No change to G08 acceptance or timing policy. Source-phase and all-role VFS reports explain why mandatory commits cannot simply be removed. Original all-three-layout failed deferred qualification still stands, full-review qualification preserved. Do not repeat storage ABBA or manufacture a third disk-b receipt. Use evidence to separate durable placement variability from remaining CPU/service cost. Inspect original workflow/worker and resource constraints; identify a permitted genuinely durable placement control with unchanged journal FULL semantics and independent recovery evidence before any material qualification run. If no suitable durable contrast available, report that limitation and investigate original nonselected role/catalog and non-dispatch costs without reviving failed/weak optimizations or altering cadence. No real model/physical robot/deployment/promotion without explicit authority.
