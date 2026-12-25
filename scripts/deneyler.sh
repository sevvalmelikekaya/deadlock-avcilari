#!/usr/bin/env bash
# Tum deneyleri calistirir ve sonuclari results/ klasorune kaydeder.
set -e

cd "$(dirname "$0")/.."
BIN=./bin/uretici_tuketici
OUT=results

[ -x "$BIN" ] || make
mkdir -p "$OUT"
rm -f "$OUT"/ozet.csv "$OUT"/*_rag_*.dot

DENEYLER=(
  deney1_dusuk_yuk
  deney2_yuksek_yuk
  deney3_kilitlenme
  deney3b_kurtarmasiz
  deney3c_sirali
  deney3d_guvenli
  deney4_darbogaz
  deney5_dongusel
  deney5b_dongusel_nested
)

for d in "${DENEYLER[@]}"; do
  echo ">>> $d calistiriliyor ($(grep -E '^t:' config/$d.cfg))"
  "$BIN" -c "config/$d.cfg" -q -s 5000 \
         -o "$OUT/$d.log" -g "$OUT/${d}_rag" -r "$OUT/ozet.csv" \
         > "$OUT/${d}_konsol.txt" 2>&1
  grep -E "VERİM|Kilitlenme  " "$OUT/${d}_konsol.txt" | sed 's/^/    /'
done

echo ">>> ornek (20 sn) ve 1 sn ayrintili konsol ciktisi"
"$BIN" -c config/ornek.cfg -q -s 5000 -o "$OUT/ornek.log" > "$OUT/ornek_konsol.txt" 2>&1
"$BIN" -c config/ornek.cfg -t 1 -s 0 > "$OUT/ornek_ayrintili_konsol.txt" 2>&1

echo ""
echo "Tamamlandi. Ozet dosyasi: $OUT/ozet.csv"
