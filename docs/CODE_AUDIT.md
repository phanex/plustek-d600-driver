# Код-аудит проєкту Plustek D600

**Дата:** 2026-07-06
**Висновок:** Розробка пішла не тим шляхом. Драйвер містить 6+ критичних багів і ґрунтується на неправильних припущеннях.

---

## Баги в gl843_driver.c (6 критичних)

### BUG #1 — `ctrl_transfer()` не повертає IN-дані (рядки 35-73)
```c
// Рядок 58-61: копіює OUT-дані — OK
if (bmRequestType == 0x40 && wLength > 0 && data) { ... }
// Рядок 63: submit control transfer
// Рядок 70: free transfer — БАГ: не копіює IN-дані назад!
```
**Наслідок:** `gl843_reg_read()` та `gl843_reg_read_ext()` завжди повертають garbage.
**Фікс:** після submit, для IN-трансферів:
```c
if (bmRequestType & 0x80 && data) {
    memcpy(data, xfer->data_buffer + sizeof(usb_setup_packet_t),
           xfer->actual_num_bytes - sizeof(usb_setup_packet_t));
}
```

### BUG #2 — `gl843_bulk_read()` async без очікування (рядок 167)
```c
ret = usb_host_transfer_submit(xfer);    // ← ASYNC!
if (xfer->actual_num_bytes > 0 && buf) { // ← завжди 0
    memcpy(buf, ...);
}
```
**Наслідок:** bulk-дані ніколи не читаються.
**Фікс:** використати `usb_host_device_bulk_transfer()` (sync) або додати callback.

### BUG #3 — Init register blocks для PID_0c20, не D600 (рядок 271)
```c
static const uint8_t init_regblock_1[] = {
    0xB0, 0x7F,   // MTRTBL (з .reg файлу для PID_0c20!)
    ...
```
**Проблема:** значення взяті з `Plustek_Gl84x.reg` для пристрою **PID_0c20** (A3-1600 flatbed), а не для D600 (PID_0c27).
**Наслідок:** неправильна ініціалізація сканера.

### BUG #4 — MAXWD регістри переплутані (рядки 490-491)
```c
reg_data[idx++] = 0x0B; reg_data[idx++] = (width_px & 0xFF);   // 0x0B = MAXWD_H
reg_data[idx++] = 0x0C; reg_data[idx++] = (width_px >> 8);     // 0x0C = CCDLMT!
```
**Має бути:** `0x0A` = MAXWD (low), `0x0B` = MAXWD_H (high).

### BUG #5 — Лише 1 FEED замість 9 (рядки 508-526)
У захваті: 9 FEED + BULK_OUT команд для проведення паперу через сканер.
Драйвер: тільки 2 SCAN_CMD без BULK_OUT.

### BUG #6 — Пропущено 64-байтний статусний BULK IN (рядок 557)
У захваті: після BULK IN 29696 → BULK IN 64 (статус) → потім наступний READ.
Драйвер: читає тільки один блок, не читає статусний.

---

## Структурні проблеми

### #7 — Кнопка: драйвер використовує GPIOB polling (Linux/SANE), а не interrupt EP 0x83
- Рядок 12: "Button press: READ_REG(0x43)" — НЕПРАВИЛЬНО
- Реально: кнопка через `READ_EXT(wIdx=33)` на Linux, через **interrupt EP 0x83** на Windows
- Для ESP32: потрібно чекати на EP 0x83, не поллінг

### #8 — Коментар про scan sequence не відповідає захвату
- Рядок 14: "SCAN_CMD(FEED 576) -> SCAN_CMD(START 15112)" — спрощено до невпізнаваності
- Реально: 9+ FEED + BULK_OUT + 380 READ + eject

### #9 — init_regblock_scan використовує довільні значення
- DPISET=0x4C,0x05, SCANMOD=0x01, CHSET=0x03, MTRPWM=0x80...
- Не підтверджено захватом (у захваті цих регістрів нема)

---

## Що працює правильно

1. **bReq selection**: `(wLength < 2) ? 12 : 4` — ✅
2. **wValue константи**: 0x0083, 0x0084, 0x008E, 0x008C, 0x0082 — ✅
3. **gl843_regmap.h**: адреси регістрів правильні — ✅
4. **SCAN_CMD структура**: direction, mode_flags, opcode, size LE16 — ✅
5. **Поллінг-цикл**: WRITE_REG(0,addr) → READ_EXT(bank) → READ_REG(0) — ✅
6. **Bulk endpoints**: 0x81 IN, 0x02 OUT — ✅

---

## Рекомендації

1. **Виправити ctrl_transfer()** — критично для всього
2. **Виправити bulk_read()** — критично для читання даних
3. **Замінити init_regblock_1** — використати реальну послідовність з захвату або новий cold-boot захват
4. **Виправити MAXWD адреси** — використати константи з regmap.h
5. **Додати повну послідовність FEED+BULK_OUT** — замість 2 команд → 9+ команд
6. **Використати interrupt EP 0x83 для кнопки** — замість GPIOB polling
7. **Додати читання 64-байтних статусних блоків** — між основними bulk-читаннями
