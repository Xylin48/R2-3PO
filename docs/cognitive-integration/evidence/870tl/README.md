# Audit 870tl execution evidence

The original branch tip was `d7ff9d9cd263d58c61d90aac66a9e8924454ea79` with tree `8d9f42a04a63996a236c281f816735873772b40d`. The earlier G02 catalog and the G01 native migration and pending compatibility evidence are retained in [Audit 870tk](../870tk/README.md).

| Executed local revision | Published source-equivalent revision | Git tree |
|---|---|---|
| `0b0716d34780d800cedc11e354839db044a27068` | `4390d156461858dbae6df2eed1c55eca3bb9d387` | `22911ed88571d9af20eef4b44e4d1b2b7f9fd86b` |
| `91a0321942177bffba534ea973a5421199b21af6` | `2f0a47221d444dae8cd65638e79c5b8dae7872ad` | `e533b23b1c64b93d091599944763ca4955b7afdc` |
| `4717260` | `d3ad293191537ff32cf82d5fe1d3499ad2ca5a4d` | `0c89c2b62f0d73cf13f82657f3db26491ac991d9` |

## Native template and recovered publication

[native-template-and-fault-reproduction.tar.xz](native-template-and-fault-reproduction.tar.xz) contains the five native owner databases and marker from the original compile-disabled host, the verified template seal, the failed restored fault-chain receipts and database images, and the successful replay of the same stopped cut. It also retains the networking and LeakSanitizer probes. Archive SHA-256 `5a2aebb77a72ef970d389a5503059d46accb46e2b3e51611451e02b2c9ff115d`. Native-only seal SHA-256 `216891c31a7e269f5a156b29e709e4f49bd9b6034f27df62938ce976f6b5eb63`.

The original native reader refused the first read in a restored boundary-3 operation. In both builds this advanced the owner history barrier and made the accepted review temporarily ineligible, even after the same native records returned. The fix retries a transient unavailable probe or exact read before writing the delivery observation. Generation changes, missing rows and the general evidence observer retain their previous handling. The same DELETE-mode cut then produced wait, prefix, denied publication, denied acknowledgement and successful replay, in order. The refused publication produced zero results and the final replay retained exactly one. The acceptance driver now also checks that the unavailable read leaves the projected cut intact.

## Session capabilities

IPv4 and IPv6 socket creation failed with EPERM. The more specific Unix-socket check found that stream and datagram creation succeeded but bind failed with EPERM. The attached capability report supersedes the preliminary report about Unix-socket creation. The original IPv4 scripted fixture and Ollama API remained inaccessible. The separate leak-enabled process exited 1 with the LeakSanitizer process inspection failure. AddressSanitizer and UndefinedBehaviorSanitizer results are attributable to their individual run settings and receipts.

The matched reasoning owner suite calls the original parser and application entry points in-process with scripted decisions. Its initial strict build failed because the fixture omitted the header declaring the original formation parser. Including the existing header corrected that compilation failure. The separate full executable scripted workload still needs a supported loopback environment.
