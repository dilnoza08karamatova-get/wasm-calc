# Kalkulyator: C++ → WebAssembly

## Jonli demo

https://dilnoza08karamatova-get.github.io/wasm-calc/

Hisoblash dvigateli C++17 da yozilgan (recursive descent parser), Emscripten bilan WebAssembly'ga
kompilyatsiya qilinadi va bitta `index.html` faylga joylanadi. Server ham, internet ham kerak emas.

## Papka tuzilmasi

| Fayl | Vazifasi |
|---|---|
| `calc.cpp` | Hisoblash dvigateli: Lexer → Parser → JSON. JS uchun yagona funksiya: `evaluate` |
| `shell.html` | Interfeys (HTML + CSS + JS). Emscripten shablon sifatida ishlatadi |
| `build.sh` | Build skripti (`em++`) |
| `index.html` | Tayyor natija: interfeys + Wasm bitta faylda (GitHub Pages bosh sahifasi) |
| `.nojekyll` | GitHub Pages fayllarni Jekyll'siz, o'zgartirmasdan tarqatishi uchun |
| `code-view.html` | Manba kodini rangli ko'rinishda ko'rsatadigan sahifa |

## Ishga tushirish

`index.html` ni ikki marta bosing (yoki `xdg-open index.html`). Fayl `file://` orqali ishlaydi.

## emsdk o'rnatish (sudo'siz)

```bash
git clone https://github.com/emscripten-core/emsdk.git ~/emsdk
cd ~/emsdk && ./emsdk install latest && ./emsdk activate latest
source ~/emsdk/emsdk_env.sh        # har yangi terminalda (yoki build.sh o'zi topadi)
```

## Build

```bash
./build.sh
```

Ichida quyidagi buyruq bor (Emscripten 7.0.5 da barcha flaglar o'zgarishsiz ishladi):

```bash
em++ calc.cpp -O2 -std=c++17 -fexceptions -sSINGLE_FILE=1 -sEXPORTED_FUNCTIONS=_evaluate \
     -sEXPORTED_RUNTIME_METHODS=cwrap -sFILESYSTEM=0 -sENVIRONMENT=web -sMINIFY_HTML=0 \
     --shell-file shell.html -o index.html
```

`em++` PATH'da bo'lmasa, `build.sh` uni `$EMSDK`, `~/emsdk` va `$HOME` ichidan qidiradi.

### Wasm'ni alohida fayl qilish

`-sSINGLE_FILE=1` ni olib tashlang. Natijada `index.html`, `index.js` va `index.wasm`
chiqadi. Brauzer `file://` dan `.wasm` ni yuklamaydi, shuning uchun lokal server kerak:

```bash
python3 -m http.server 8000
# brauzerda: http://localhost:8000/
```

## Terminalda sinash (CLI)

```bash
g++ -std=c++17 -Wall -Wextra -DCALC_CLI calc.cpp -o /tmp/calc_cli
/tmp/calc_cli "2^3^2"              # 512
/tmp/calc_cli "10/(5-5)"           # xato, pos va ^ belgisi bilan
/tmp/calc_cli --json "2(3+4)"      # {"ok":true,"result":"14"} — JS ko'radigan JSON
echo "1+1" | /tmp/calc_cli         # stdin'dan qatorma-qator
```

## Sintaksis

| Yozuv | Misol | Natija |
|---|---|---|
| `+ - * /` | `-5 + (3 * 2)` | `1` |
| Daraja `^` (o'ngdan chapga) | `2^3^2` | `512` |
| Unar minus darajadan past | `-2^2` | `-4` |
| Manfiy daraja | `2^-2` | `0.25` |
| Unar minus/plus | `--5`, `2*-3` | `5`, `-6` |
| Yashirin ko'paytirish | `2(3+4)` | `14` |
| O'nli kasr | `3.14`, `.5`, `5.` | |
| Ilmiy yozuv | `1e3`, `1e-3` | `1000`, `0.001` |
| Ichma-ich qavslar | 64 darajagacha | |

Natija `%.15g` formatida (`0.1+0.2` → `0.3`). Interfeys `× ✕ → *`, `÷ : → /`, `− – — → -`, `, → .`
almashtiradi (har biri 1 belgi → 1 belgi, xato joyi siljimaydi).

Xatolar: nolga bo'lish (`0^-1` ham), yopilmagan/ortiqcha/bo'sh qavs, tugallanmagan ifoda, ortiqcha
amal belgisi, `2 3`, noto'g'ri son (`1.2.3`), noma'lum belgi, overflow, haqiqiy bo'lmagan natija
(`(-8)^0.5`), 1000 belgidan uzun kirish, 64 darajadan chuqur ichma-ichlik.

## Klaviatura

| Tugma | Amal |
|---|---|
| `Enter` yoki `=` | Hisoblash |
| `Esc` | Tozalash |
| `↑` / `↓` | Oldingi misollar (yozilayotgan qoralama saqlanadi) |
| `Backspace` | Oxirgi belgini o'chirish |

Natijadan keyin operator yozilsa hisob davom etadi, raqam, nuqta yoki qavs yozilsa yangi misol boshlanadi.

## C++ ↔ JS aloqasi

C++ tomonda bitta funksiya eksport qilinadi:

```cpp
extern "C" EMSCRIPTEN_KEEPALIVE const char* evaluate(const char* expr);
```

JS uni `Module.cwrap('evaluate', 'string', ['string'])` bilan oladi. JS satri UTF-8 ga o'girilib
Wasm xotirasiga yoziladi. C++ natijani statik `std::string` ichida JSON sifatida qaytaradi, `cwrap` esa
uni darhol JS satriga nusxalaydi:

```json
{"ok":true,"result":"14"}
{"ok":false,"error":"Nolga bo'lish mumkin emas","pos":2}
```

`pos` — xato joyining JS satridagi indeksi (UTF-16). Interfeys kursorni shu joyga qo'yadi.
C++ ichida xatolar `CalcError{message, pos}` sifatida `throw` qilinadi va `evaluate` ularni JSON'ga aylantiradi.
