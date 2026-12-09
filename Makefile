CC ?= gcc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2
LDLIBS ?= -lcurl -lsqlite3 -lpthread -ljson-c -lpulse-simple -lpulse -lm

SOURCES = r2.c shell.c holidays/XmasShell.c holidays/SpookyShell.c r2_diary.c Log.c Reality.c Addiction.c Reward.c AlternateSelf.c Imagination.c SensoryJournal.c Visual.c Ears.c AudioDiscovery.c AudioCapture.c AudioFile.c Eyes.c R2Sounds.c R2Reply.c
HEADERS = holidays/XmasShell.h holidays/SpookyShell.h r2.h r2_evidence.h r2_evidence_sqlite.h r2_evidence_identity.h r2_evidence_identity_sqlite.h r2_input.h r2_context_budget.h shell.h r2_diary.h Log.h Reality.h Addiction.h Reward.h AlternateSelf.h Imagination.h SensoryJournal.h Visual.h Ears.h AudioDiscovery.h AudioCapture.h AudioFile.h Eyes.h R2Sounds.h R2Reply.h
COGNITIVE ?= 0
ifeq ($(COGNITIVE),1)
TARGET ?= r2-cognitive
COGNITIVE_CPPFLAGS = -DR2_ENABLE_COGNITIVE_INTEGRATION
COGNITIVE_LDLIBS = -lcrypto
HEADERS += $(wildcard r2_ci_*.h)
else
TARGET ?= r2
endif

.PHONY: all clean
all: $(TARGET)

$(TARGET): $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(COGNITIVE_CPPFLAGS) $(SOURCES) -o $@ $(LDLIBS) $(COGNITIVE_LDLIBS)

clean:
	rm -f $(TARGET)
