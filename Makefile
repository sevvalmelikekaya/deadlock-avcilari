# Uretici-Tuketici Sistemi ve Kilitlenme Dedektoru - Makefile
#
#   make            -> projeyi derler, bin/uretici_tuketici olusur
#   make run        -> odevdeki ornek yapilandirmayla (config/ornek.cfg) 20 sn calistirir
#   make deneyler   -> tum deneyleri 60'ar sn calistirir, ciktilar results/ altina yazilir
#   make clean      -> derleme ciktilarini (build/, bin/) siler

# Derleyici ve secenekler: C11 standardi, tum uyarilar acik, pthread kutuphanesi
CC      = gcc
CFLAGS  = -std=c11 -O2 -Wall -Wextra -g -pthread -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -Isrc -Isrc/common
LDFLAGS = -pthread

# Ara dosyalar build/, calistirilabilir dosya bin/ altinda olusur
OBJDIR  = build
BINDIR  = bin
TARGET  = $(BINDIR)/uretici_tuketici

# src/ ve src/common/ altindaki tum .c dosyalari derlenir
SRCS    = $(wildcard src/*.c) $(wildcard src/common/*.c)
OBJS    = $(patsubst src/%.c,$(OBJDIR)/%.o,$(SRCS))

.PHONY: all run deneyler clean

all: $(TARGET)

# Tum .o dosyalarini birlestirip programi olustur (link)
$(TARGET): $(OBJS)
	@mkdir -p $(BINDIR)
	$(CC) $(OBJS) -o $@ $(LDFLAGS)

# Her .c dosyasini ayri ayri .o dosyasina derle
$(OBJDIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

run: $(TARGET)
	./$(TARGET) -c config/ornek.cfg -i -o results/ornek.log

# bash ile calistirilir; boylece betigin calistirma izni olmasa da calisir
deneyler: $(TARGET)
	bash scripts/deneyler.sh

clean:
	rm -rf $(OBJDIR) $(BINDIR)
