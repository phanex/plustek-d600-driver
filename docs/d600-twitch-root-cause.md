# D600 / GL843: тіпання після кольорового скану на ESP32-S3

Дата: 2026-12-24. База: `phanex/plustek-d600-driver` @ `2e961f4`, live-матриця Antigravity/Dmytro, даташит GL843, SANE genesys `gl843.cpp`.
Статус: гіпотеза з високою впевненістю, але ще не підтверджена на залізі. Фікс не «знайдено», а звужено до 3 дешевих експериментів.

## Короткий висновок

Найімовірніше, це не «залишкові дані», не живлення і не лампа сама по собі. Це автономний **buffer-full / backtracking sequencer** GL843:

1. Vendor-послідовність розрахована на USB High-Speed. Фінальний pre-stream стан усіх режимів: `0x02=0x10`, тобто лише MTRPWR. Біт **ACDCDIS=0**, а за даташитом це буквально «enable carriage backtracking when image buffer is full».
2. На ESP32-S3 Full-Speed drain упирається в шину: mode0 29760 Б / ~24 мс ≈ 1.24 МБ/с. ASIC виробляє швидше, ніж хост забирає, SDRAM-буфер регулярно повний, і ASIC сам робить backtrack/rescan-цикли: мотор туди-сюди, CIS RGB циклить на темпі LPERIOD. Тому mode2 (LPERIOD 2800 проти 1400) тіпає і блимає рівно вдвічі повільніше.
3. Кольорові режими відрізняються від сірих не лише `0x04` FILTER (Color проти Green). Головне для цього механізму: **BUFSEL** mode0 `0x63` / mode2 `0x88` проти gray `0x0C` / `0x17`, і **MAXWD** `0x001680` проти `0x0041AA`. Сірі режими впираються в buffer-condition рано й мілко, кольорові — пізно й глибоко, тож «борг» recovery-циклів накопичується.
4. Хост зупиняє скан тим, що перестає просити блоки, плюс `gl843_safe_stop()`. Але LINCNT (22407 у mode0) ніколи не досягається, скан для ASIC ніколи не «завершується» штатно, а вже запущений backtracking-sequencer простими записами не скасовується. Він дограє накопичене ~9–10 с і сам зупиняється.
5. Split `235 + 5 с + 240` чистий, бо кожна сесія нижча за поріг накопичення, а replay pre-stream переініціалізує стан. Тривалість тіпання росте з перевищенням порогу (267 блоків — 2 тіпання, 350 — 3–4 с, 475 — 9–10 с), що узгоджується з накопиченням, а не з одноразовою подією в кінці.

Поріг ~235–267 блоків mode0 — це ~7.0–7.9 МБ. Схоже на порядок розміру SDRAM/буфера, але точний розмір SDRAM у D600 з наявних матеріалів не доведено, тому це лише підтримувальна ознака, не факт.

Можливий зв'язок із раннім кінцем паперу: той самий buffer-full backtracking на FS рухає папір назад під час скану, і сенсор/EP83-події в цей момент можуть виглядати як кінець паперу. Це гіпотеза, не доведено; перевіряється тим самим експериментом №1.

## Чому kill-writes не допомогли

Семантика регістрів у коді/SSOT місцями не збігається з даташитом, тому частина «вбивств» била не туди:

- `0x67..0x69` — не LED PWM, а STEPSEL/MTRPWM, FSTPSEL/FASTPWM, FSHDEC.
- `0x5B` — не coil current, а MTRTBL/GMMADDR high.
- `0x6C/0x6D/0x6E/0x6F/0xA6` — GPIO/GPO, сенсорна обв'язка Plustek, не sequencer.
- `0x02=0x00` вимикає MTRPWR, але лишає **ACDCDIS=0**: backtracking формально досі дозволений.
- `0x01=0xA2` знімає SCAN, але, судячи з live-тестів, не абортить уже запущений buffer-full recovery.
- USB-тиша і `bulk_drain=0` лише доводять, що хост тут ні до чого: sequencer автономний, VALIDWORD у дампі вже 0, R41 `0xAD -> 0xCC`.

`gl843_safe_stop()` — `firmware/esp32/main/gl843_driver.c:485`, один block-write `7E=00 5B=00 02=00 01=A2 6C=12 A6=08`. Коментар у `gl843_driver.h:63` про «cuts PWM/coils/CIS LEDs» за даташитом неточний.
`gl843_replay_pre_stream()` — `gl843_driver.c:621`, чистий replay згенерованих кроків без override-ів; тому будь-який pre-scan експеримент через поточний `dbg_ctrl` неможливий: replay перезапише регістри.
Виклик: `main.c:390` replay, `main.c:396` block loop, `main.c:425` safe_stop.

## Лічильники з дампа

- `0x48..0x4A` FEDCNT: 267 блоків `0x0642A8`, 475 блоків `0x080EAF`. Нахил ≈568/блок, переповнення немає близько.
- `0x4B..0x4D` SCANCNT: 267 блоків `0x3245`, 475 блоків `0x45D4`. Нахил рівно ≈24/блок, intercept ≈6468 (pre-feed/калібрування). LINCNT mode0 22407 / 24 ≈ 934 блоки максимуму — правдоподібно для сторінки з запасом. Тобто ASIC рахує в одиницях 24/блок, і до штатного завершення скану йому далеко завжди.

## Експерименти, за порядком

Усі значення в JSON — **десяткові**, бо `web_server.c:731` парсить `valueint`. Один змінний параметр за раз. Базовий тест: порожній слот, mode0, 475 блоків. Після кожного — сторінка з лінійкою/текстом: перевірити пропуски, дублі рядків, смуги.

### №0. Сьогодні, без перезбирання: SCANRESET посеред тіпання

`0x0E` — write-only SCANRESET, «initiate ASIC system including lamp and motor, control registers, internal circuit», але не DRAM-таблиці. Windows-драйвер пише туди `0x01`.

Одразу після завершення скану, поки тіпає:

```bash
curl -X POST http://<esp32>/api/dbg_ctrl -H 'Content-Type: application/json' \
-d '{"regs":[[14,1]],"reg_dump":true}'
```

Якщо тіпання обривається миттєво — sequencer скидається software reset-ом, і постійний варіант «SCANRESET у safe_stop + re-arm сенсорів» життєздатний. Ризик: скидає GPIO/сенсорний стан, перед наступним сканом потрібні arm+replay (replay і так робиться щоразу). Якщо не обривається — теж цінний результат: reset не чіпає цей стан.

### №1. Головний кандидат на постійний фікс: ACDCDIS=1 до скану

Після replay, перед block loop: `0x02: 0x10 -> 0x50` (MTRPWR + ACDCDIS). SANE робить саме це для високих роздільностей і моделей із `DISABLE_BUFFER_FULL_MOVE`.

Потрібен патч `d600-fs-bufferfull-experiments.patch` (додає `pre_scan_regs` у `dbg_ctrl`, застосовуються після replay; один білд на всі варіанти):

```bash
curl -X POST http://<esp32>/api/dbg_ctrl -H 'Content-Type: application/json' \
-d '{"pre_scan_regs":[[2,80]]}'
# далі звичайний скан mode0 475 блоків, порожній слот
# скинути override:
curl -X POST http://<esp32>/api/dbg_ctrl -H 'Content-Type: application/json' \
-d '{"pre_scan_regs":[]}'
```

Очікування: тіпання зникає, ASIC при повному буфері просто чекає хост. Ризик: у sheetfed папір не можна «поставити на паузу» так само чисто, як каретку flatbed — можливі розриви/дублі рядків. Тому критерій успіху — не лише тиша, а й ціла картинка на лінійці.

### №2. Якщо №1 псує картинку: мілкий BUFSEL, як у gray

```bash
curl -X POST http://<esp32>/api/dbg_ctrl -H 'Content-Type: application/json' \
-d '{"pre_scan_regs":[[32,12]]}'
```

`0x20 BUFSEL: 0x63 -> 0x0C`, ACDCDIS лишається 0. Backtracking лишається дозволеним, але спрацьовує рано й мілко, як у сірих режимах, де тіпання немає. Ризик: частіші backtrack-и, смуги, повільніше.

### №3. Діагностичний: MAXWD як у gray

```bash
curl -X POST http://<esp32>/api/dbg_ctrl -H 'Content-Type: application/json' \
-d '{"pre_scan_regs":[[53,0],[54,65],[55,170]]}'
```

`0x35..0x37 MAXWD: 0x001680 -> 0x0041AA`. За даташитом buffer-full також ставиться, коли вільного буфера менше за MAXWD, тож більший MAXWD = раніше спрацювання. Це більше діагностика механізму, ніж фікс: MAXWD бере участь в оцінці геометрії рядка, можливі побічні ефекти.

### Не робити / низький пріоритет

- Chunking по ~200 блоків: уже доведений split-тестом workaround, але це не root-cause fix і ріже позицію паперу/LINCNT-логіку. Лишити як запасний варіант.
- USB reset: re-enumeration, втрата стану, не лікує причину.
- `0x008C` extended writes: у SANE `write_0x8c(dev, 0x0f, 0x14)` — buffer end access при записі таблиць, vendor пише `index 0x0F = 0x02`. До buffer-full механізму прямого стосунку не видно.
- AGOHOME/FASTFED (`0x02` біти 5/3): flatbed-кареткові поняття, у sheetfed D600 навряд чи застосовні.
- Зменшення LINCNT під точну довжину: діагностично цікаво (ASIC нарешті «завершив» би скан сам), але довжина паперу наперед невідома, а SCANCNT intercept ~6468 робить точне значення крихким.

## Що в патчі

`d600-fs-bufferfull-experiments.patch`, 5 файлів, застосовується чисто на `2e961f4` (перевірено `patch --dry-run` + diff). Не зібрано ESP-IDF і не тестовано на залізі.

- `gl843_driver.h/.c`: `gl843_write_reg_pairs()`, `gl843_scan_reset()`, виправлений коментар safe_stop.
- `main.c`: `CMD_DBG_PRE_SCAN_REGS`, зберігання override-ів, застосування в `execute_scan_job()` після replay, лог кожного регістра.
- `scanner_app.h`, `web_server.c`: поле `pre_scan_regs` у `POST /api/dbg_ctrl`, `[]` очищає.

## Джерела

- GL843 datasheet, регістри 0x01/0x02/0x0E/0x20..0x27/0x35..0x39: https://www.alldatasheet.in/html-pdf/207014/GENESYS/GL843/6252/21/GL843.html
- SANE genesys gl843.cpp: https://git.jff.email/cgit/sane-backends.git/tree/backend/genesys/gl843.cpp?h=upstream&id=d404b8154beefa0e15ce8c96c1c539a46e28a4da
- SCANRESET `0x0e = 0x01` у Windows-драйвері GL843: https://www-user.tu-chemnitz.de/~sontag/sane/
