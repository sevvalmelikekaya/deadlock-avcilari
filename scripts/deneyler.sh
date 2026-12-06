#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# Tüm deneyleri sırayla çalıştırır ve çıktıları results/ klasörüne yazar.
#   results/<deney>_konsol.txt : terminal çıktısı (durum, kilitlenme, özet)
#   results/<deney>.log        : TÜM olaylar (kilit al/bırak, üret/tüket ...)
#   results/<deney>_rag_N.dot  : kilitlenme anındaki Kaynak Tahsis Grafiği
#   results/ozet.csv           : tüm deneylerin metrikleri (karşılaştırma)
#
# Kullanım: ./scripts/deneyler.sh            (proje kök klasöründen)
#           make deneyler
# ---------------------------------------------------------------------------
set -euo pipefail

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
  echo ">>> $d çalıştırılıyor ($(grep -E '^t:' config/$d.cfg))"
  "$BIN" -c "config/$d.cfg" -q -s 5000 \
         -o "$OUT/$d.log" -g "$OUT/${d}_rag" -r "$OUT/ozet.csv" \
         > "$OUT/${d}_konsol.txt" 2>&1
  grep -E "VERİM|Kilitlenme  " "$OUT/${d}_konsol.txt" | sed 's/^/    /'
done

# Ödev metnindeki örnek yapılandırma (20 sn) ve 1 sn'lik ayrıntılı (tüm
# kilit al/bırak olaylarını konsola basan) gösterim çıktısı
echo ">>> ornek (20 sn) ve ayrıntılı konsol örneği"
"$BIN" -c config/ornek.cfg -q -s 5000 -o "$OUT/ornek.log" > "$OUT/ornek_konsol.txt" 2>&1
"$BIN" -c config/ornek.cfg -t 1 -s 0 > "$OUT/ornek_ayrintili_konsol.txt" 2>&1

echo
echo "Bitti. Özet: $OUT/ozet.csv"
