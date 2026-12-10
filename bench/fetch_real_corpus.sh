#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/real_corpus"
mkdir -p "$DIR"

UA="lz0-bench/1.0 (https://github.com/seb3773/lz0)"

fetch_raw() {
    local out="$DIR/$1"
    local url="$2"
    if [ -s "$out" ]; then
        return 0
    fi
    echo "-> Downloading $1"
    curl -fSL -A "$UA" --retry 2 --connect-timeout 15 -o "$out.tmp" "$url"
    mv "$out.tmp" "$out"
}

fetch_bz2() {
    local out="$DIR/$1"
    local url="$2"
    if [ -s "$out" ]; then
        return 0
    fi
    echo "-> Downloading & bunzip2 $1"
    curl -fSL -A "$UA" --retry 2 --connect-timeout 15 "$url" | bzip2 -d > "$out.tmp"
    mv "$out.tmp" "$out"
}

fetch_gz() {
    local out="$DIR/$1"
    local url="$2"
    if [ -s "$out" ]; then
        return 0
    fi
    echo "-> Downloading & gunzip $1"
    curl -fSL -A "$UA" --retry 2 --connect-timeout 15 "$url" | gzip -d > "$out.tmp"
    mv "$out.tmp" "$out"
}

# 1. Silesia Corpus (genuine public benchmark corpus, ~5-10 MiB each)
fetch_bz2 "silesia_xml.xml"      "https://sun.aei.polsl.pl/~sdeor/corpus/xml.bz2"
fetch_bz2 "silesia_reymont.txt"  "https://sun.aei.polsl.pl/~sdeor/corpus/reymont.bz2"
fetch_bz2 "silesia_osdb.db"      "https://sun.aei.polsl.pl/~sdeor/corpus/osdb.bz2"
fetch_bz2 "silesia_ooffice.dll"  "https://sun.aei.polsl.pl/~sdeor/corpus/ooffice.bz2"
fetch_bz2 "silesia_sao.bin"      "https://sun.aei.polsl.pl/~sdeor/corpus/sao.bz2"
fetch_bz2 "silesia_mr.raw"       "https://sun.aei.polsl.pl/~sdeor/corpus/mr.bz2"
fetch_bz2 "silesia_xray.raw"     "https://sun.aei.polsl.pl/~sdeor/corpus/x-ray.bz2"

# 2. Structured data, logs, bioinformatics, 3D, source tarball, network capture
fetch_raw "airport_codes.csv"    "https://raw.githubusercontent.com/datasets/airport-codes/main/data/airport-codes.csv"
fetch_raw "countries.geojson"    "https://raw.githubusercontent.com/datasets/geo-countries/master/data/countries.geojson"
fetch_raw "github_events.json"   "https://raw.githubusercontent.com/json-iterator/test-data/master/large-file.json"
fetch_raw "employees_dept.sql"   "https://raw.githubusercontent.com/datacharmer/test_db/master/load_dept_emp.dump"
fetch_raw "sakila.sqlite"        "https://raw.githubusercontent.com/bradleygrant/sakila-sqlite3/main/sakila_master.db"
fetch_raw "ics_dns.log"          "https://raw.githubusercontent.com/automayt/ICS-pcap/master/Additional%20Captures/4SICS-GeekLounge-151022/dns.log"
fetch_gz  "ecoli.fasta"          "https://ftp.ncbi.nlm.nih.gov/genomes/all/GCF/000/005/845/GCF_000005845.2_ASM584v2/GCF_000005845.2_ASM584v2_genomic.fna.gz"
fetch_raw "stanford_bunny.obj"   "https://raw.githubusercontent.com/alecjacobson/common-3d-test-models/master/data/stanford-bunny.obj"
fetch_raw "NotoSans.ttf"         "https://raw.githubusercontent.com/google/fonts/main/ofl/notosans/NotoSans%5Bwdth%2Cwght%5D.ttf"
fetch_gz  "lz4_src.tar"          "https://github.com/lz4/lz4/archive/refs/tags/v1.10.0.tar.gz"
fetch_raw "wireshark.pcap"       "https://www.wireshark.org/download/automated/captures/fuzz-2006-07-05-1209.pcap"

# 3. Genuine Wikimedia Commons multimedia, vector SVG, PDF & GitHub Office DOCX
fetch_raw "harta_racovita.svg"   "https://upload.wikimedia.org/wikipedia/commons/7/7c/HartaIstoric%C4%83Racovi%C8%9Ba.svg"
fetch_raw "london_rain.wav"      "https://upload.wikimedia.org/wikipedia/commons/7/73/Rain_and_wind_in_London_2026_08_28.wav"
fetch_raw "synthwave.flac"       "https://upload.wikimedia.org/wikipedia/commons/a/ab/Alexi_Action_-_I_Am_Robot_%28dark_synthwave%29.flac"
fetch_raw "swansong.ogg"         "https://upload.wikimedia.org/wikipedia/commons/c/c2/Josh_Woodward_-_Swansong.ogg"
fetch_raw "poe_tale.mp3"         "https://upload.wikimedia.org/wikipedia/commons/f/f9/Creepytalesbypoe_11_poe.mp3"
fetch_raw "bookshop.jpg"         "https://upload.wikimedia.org/wikipedia/commons/3/39/E_Lansing_Curious_Book_Shop.jpg"
fetch_raw "ball_bearing.png"     "https://upload.wikimedia.org/wikipedia/commons/4/4a/Ball-bearing-numbered.png"
fetch_raw "brandwezen.tif"       "https://upload.wikimedia.org/wikipedia/commons/5/5b/Brandwezen_brandspuitpenning_wijk_20_no_19%2C_objectnr_PA_1074.tif"
fetch_raw "omakuva.webp"         "https://upload.wikimedia.org/wikipedia/commons/7/72/Omakuva_Ellen_Thesleff_1894-1895_Ateneum.webp"
fetch_raw "ozone_layer.gif"      "https://upload.wikimedia.org/wikipedia/commons/c/c2/Future_ozone_layer_concentrations-ar.gif"
fetch_raw "big_buck_bunny.mp4"   "https://raw.githubusercontent.com/mediaelement/mediaelement-files/master/big_buck_bunny.mp4"
fetch_raw "nasa_manual.pdf"      "https://upload.wikimedia.org/wikipedia/commons/8/8d/LX-200720231857.pdf"
fetch_raw "tika_word.docx"       "https://raw.githubusercontent.com/apache/tika/main/tika-parsers/tika-parsers-standard/tika-parsers-standard-modules/tika-parser-microsoft-module/src/test/resources/test-documents/testWORD.docx"

# 4. Medium 50 KiB - 1 MiB real web files across formats
fetch_raw "med_tsconfig.json"    "https://raw.githubusercontent.com/SchemaStore/schemastore/master/src/schemas/json/tsconfig.json"
fetch_raw "med_population.csv"   "https://raw.githubusercontent.com/datasets/population/master/data/population.csv"
fetch_raw "med_chinook.sql"      "https://raw.githubusercontent.com/lerocha/chinook-database/master/ChinookDatabase/DataSources/Chinook_Sqlite.sql"
fetch_raw "med_chinook.sqlite"   "https://raw.githubusercontent.com/lerocha/chinook-database/master/ChinookDatabase/DataSources/Chinook_Sqlite.sqlite"
fetch_raw "med_Inter.ttf"        "https://raw.githubusercontent.com/google/fonts/main/ofl/inter/Inter%5Bopsz%2Cwght%5D.ttf"
fetch_raw "med_wireshark.pcap"   "https://www.wireshark.org/download/automated/captures/fuzz-2006-08-26-7561.pcap"
fetch_raw "med_markitdown.docx"  "https://raw.githubusercontent.com/microsoft/markitdown/main/packages/markitdown/tests/test_files/test.docx"
fetch_raw "med_an_calor.pdf"     "https://upload.wikimedia.org/wikipedia/commons/1/1f/An_calor_%26_frigus_sunt_qualitates_principes_%26_maxime_actuosae_%3F_%28IA_BIUSante_ms02322_ms02337ax02x0107%29.pdf"
fetch_raw "med_reflex.svg"       "https://upload.wikimedia.org/wikipedia/commons/e/ef/Reflex_camera_%28description%29.svg"
fetch_raw "med_ekia.wav"         "https://upload.wikimedia.org/wikipedia/commons/5/5e/Ekia.1.wav"
fetch_raw "med_sw_ke.flac"       "https://upload.wikimedia.org/wikipedia/commons/4/4f/Sw-ke-themanini_na_tisa.flac"
fetch_raw "med_flycatcher.mp3"   "https://upload.wikimedia.org/wikipedia/commons/4/4b/Nephelomyias_pulcher_-_Handsome_Flycatcher_XC251246.mp3"
fetch_raw "med_mtr_hk.jpg"       "https://upload.wikimedia.org/wikipedia/commons/e/eb/MTR_Hong_Kong_station_Tiu_Keng_Leng.JPG"
fetch_raw "med_wasp.png"         "https://upload.wikimedia.org/wikipedia/commons/b/bd/Wasp_morphology.png"
fetch_raw "med_omega.webp"       "https://upload.wikimedia.org/wikipedia/commons/b/bd/Omega_international_mg.webp"

# Real uncompressed RGB bitmap decoded from real photograph bookshop.jpg (cropped/native) -> skip duplicate if ball_bearing_raw.bmp exists
if [ -s "$DIR/ball_bearing.png" ] && [ ! -s "$DIR/ball_bearing_raw.bmp" ]; then
    echo "-> Decoding real PNG pixels to ball_bearing_raw.bmp"
    python3 - "$DIR/ball_bearing.png" "$DIR/ball_bearing_raw.bmp" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB")
im.save(sys.argv[2], format="BMP")
PY
fi

echo "==> Real corpus ready in $DIR"
ls -lh "$DIR"

