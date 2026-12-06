# ---------------------------------------------------------------------------
# Üretici-Tüketici Sistemi ve Kilitlenme Dedektörü - Makefile
#
#   make            -> projeyi derler (bin/uretici_tuketici)
#   make run        -> örnek yapılandırmayla (config/ornek.cfg, 20 sn) çalıştırır
#   make deneyler   -> 5 deneyi 60'ar saniye çalıştırır, çıktılar results/ altında
#   make clean      -> derleme çıktılarını siler
# ---------------------------------------------------------------------------

CC      ?= gcc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Wpedantic -g
CFLAGS  += -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -Isrc -Isrc/common
LDFLAGS += -pthread
CFLAGS  += -pthread

SRCDIR  := src
OBJDIR  := build
BINDIR  := bin
TARGET  := $(BINDIR)/uretici_tuketici

# src/ ve src/common/ altındaki tüm .c dosyaları
SRCS    := $(wildcard $(SRCDIR)/*.c) $(wildcard $(SRCDIR)/common/*.c)
OBJS    := $(patsubst $(SRCDIR)/%.c,$(OBJDIR)/%.o,$(SRCS))
DEPS    := $(OBJS:.o=.d)

.PHONY: all run deneyler clean

all: $(TARGET)

$(TARGET): $(OBJS) | $(BINDIR)
	$(CC) $(OBJS) -o $@ $(LDFLAGS)

# -MMD -MP: başlık dosyası değişince ilgili .c dosyaları yeniden derlenir
$(OBJDIR)/%.o: $(SRCDIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BINDIR):
	@mkdir -p $@

run: $(TARGET)
	./$(TARGET) -c config/ornek.cfg -i -o results/ornek.log

deneyler: $(TARGET)
	./scripts/deneyler.sh

clean:
	rm -rf $(OBJDIR) $(BINDIR)

-include $(DEPS)
