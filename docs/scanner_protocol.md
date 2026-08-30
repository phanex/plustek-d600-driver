# Plustek MobileOffice D600 (GL843) USB Protocol — Полный анализ

## 1. Информация об устройстве

| Параметр | Значение |
|----------|----------|
| Модель | Plustek MobileOffice D600 |
| USB VID/PID | 0x07B3 / 0x0C27 |
| Чипсет | Genesys Logic GL843 |
| Класс устройства | 0xFF (Vendor Specific) |
| Тип | ADF-сканер (sheet-fed), simplex+duplex |
| Макс. DPI | 600 (аппаратно 1600) |
| Режимы цвета | BW, Gray, Color (colorMode=7) |
| Кнопки | 1 физическая (7 логических через GPIO) |
| Linux backend | libsane-pl84x.so |
| Windows driver | WIA (WIA7C105.dll) |

## 2. Фазы протокола

| Фаза | Фреймы | Пакетов | Control | Bulk | Описание |
|------|--------|---------|---------|------|----------|
| init | 1-1626 | 812 | 812 | 0 | USB enumeration + polling indirect-address regs |
| prescan | N/A | 0 | 0 | 0 | Регистровые блоки + scan config |
| scan | 1628-6093 | 3053 | 1409 | 1644 | Bulk transfer изображения + поллинг статуса |
| postscan | 6094-36872 | 15390 | 15390 | 0 | Возврат к idle поллингу |

## 3. USB Vendor Commands

### 3.1 Control Transfer (bReq=12) — доступ к регистрам GL843

| bmReqType | bReq | wValue | Назначение |
|-----------|------|--------|------------|
| 0x40 | 12 | 0x0083 | WRITE_REG — запись в рег.0 (установка косвенного адреса в data[0]) |
| 0xC0 | 12 | 0x0084 | READ_REG — чтение из рег.0 (возвращает значение по косвенному адресу) |
| 0xC0 | 12 | 0x008E | READ_EXT — чтение расширенного регистра (банк в wIndex) |
| 0x40 | 12 | 0x008C | WRITE_EXT — запись в расширенный регистр |

**Косвенная адресация через регистр 0** — ключевой механизм GL843:

```
1. WRITE_REG(0, ADDR)  — установить указатель на регистр ADDR
2. READ_EXT(bank=0x32) — прочитать статусную информацию (всегда 0x55 при online)
3. READ_REG(0)        — прочитать значение по косвенному адресу ADDR
```

### 3.2 Control Transfer (bReq=4) — команды сканирования

| bmReqType | bReq | wValue | Назначение |
|-----------|------|--------|------------|
| 0x40 | 4 | 0x0083 | WRITE_REGBLOCK — запись блока регистров (пары addr,val в data) |
| 0x40 | 4 | 0x0082 | SCAN_CMD — 8-байтовая команда управления сканированием |

### 3.3 Bulk Endpoints

| Endpoint | Dir | MaxPkt | Назначение |
|----------|-----|--------|------------|
| 0x81 | IN | 512 | Данные сканирования от сканера |
| 0x02 | OUT | 512 | Команды сканеру |

## 4. Протокол кнопки и датчиков

### 4.1 Поллинг-цикл в фазе idle

В фазе idle (после инициализации) драйвер непрерывно опрашивает состояние сканера:

```
while (true) {
    gl843_write_reg(0, 0x41);       // установить косвенный адрес = DEVICE_STATUS
    status1 = gl843_read_ext(0x32); // всегда 0x55 (сканер отвечает)
    status2 = gl843_read_reg(0);    // 0xC8 = готов, без бумаги, кнопка не нажата
    // status2 биты:
    //   0xC8 = IDLE (нет документа, кнопка не нажата)
    //   0xC0 = документ обнаружен?
    //   0x00 = активное сканирование
    //   0xA2 = завершение сканирования
    sleep(100ms);
}
```

### 4.2 Косвенные регистры (доступ через REG 0)

| Адрес | Название | Значение idle | Описание |
|-------|----------|---------------|----------|
| 0x06 | CHIP_VERSION | 0x18 | Версия чипа/статус инициализации |
| 0x41 | DEVICE_STATUS | 0xC8 | Основной статус: бит 7=1 ready, бит 3=1 no paper? |
| 0x42 | MOTOR_STATUS | — | Статус мотора |
| 0x43 | SENSOR_STATUS | — | Датчики бумаги + кнопка |

### 4.3 Датчики и GPIO

Кнопка сканера подключена к GPIO пинам GL843. Согласно `.reg` файлу:
- `BUTTONS = 7` (7 логических кнопок)
- `BUTTONID = 12,40,4,8,32,64,96` (битовые маски кнопок)

Регистры GPIO (прямой доступ, не косвенный):
| Регистр | Адрес | Назначение |
|---------|-------|------------|
| GPI0_7 | 0xA3 | Входные пины 0-7 (кнопка + датчики?) |
| GPI8_15 | 0xA4 | Входные пины 8-15 |
| GPO0_7 | 0x9D | Выходные пины 0-7 (LED, motor enable) |
| GPOE0_7 | 0xA0 | Output enable для пинов 0-7 |

**Важно:** в данном захвате нет прямых чтений GPIO — датчики читаются через косвенную адресацию (READ_INDIRECT).

## 5. Протокол подачи бумаги (paper feeding)

### 5.1 Последовательность «прикусывания» (paper bite)

Когда пользователь вставляет документ, сканер детектирует его и делает короткую протяжку:

```
// 1. Сенсор документа (косвенный адрес 0x43) меняет состояние
// 2. Драйвер отправляет команду FEED:
gl843_scan_cmd({0x01, 0x00, 0x00, 0x00, 0x40, 0x02, 0x00, 0x00});
//    direction=0x01 (FEED), size=0x0240=576 шагов мотора
// 3. Мотор протягивает бумагу на несколько мм
// 4. Сканер ждет нажатия кнопки
```

## 6. Протокол сканирования (simplex)

### 6.1 Pre-scan конфигурация (фаза prescan)

16 команд bReq=4 (WRITE_REGBLOCK + SCAN_CMD), настраивающих регистры сканирования:

| Фрейм | Команда | Детали |
|-------|---------|--------|

### 6.2 Основные SCAN_CMD в фазе сканирования

| Фрейм | Команда | Интерпретация |
|-------|---------|---------------|
| 1884 | SCAN_CMD | dir=FEED mode=0x00 size=15112 [START_SCAN 15112] |
| 1930 | SCAN_CMD | dir=FEED mode=0x00 size=512  |
| 2038 | SCAN_CMD | dir=FEED mode=0x00 size=1536  |
| 2780 | SCAN_CMD | dir=SCAN_READ mode=0x82 size=29760 [READ_DATA 29760] |
| 5826 | SCAN_CMD | dir=SCAN_READ mode=0x82 size=64 [ADF/DUPLEX_MODE] |
| 6028 | SCAN_CMD | dir=SCAN_READ mode=0x82 size=18600  |

### 6.3 Bulk-данные сканирования

**Всего:** 811 пакетов, 12041704 байт (11759 KB)

| Размер | Кол-во | Содержимое |
|--------|--------|------------|
| 64 | 405 | Статусный блок |
| 168 | 1 | Статусный блок |
| 18432 | 1 | Блок данных (частичная строка) |
| 29696 | 404 | Блок данных строки (полная строка ~5104 пикс × RGB × 2 байт?) |

### 6.4 Поллинг статуса во время сканирования

Во время фазы scan драйвер меняет косвенный адрес на 0x20 и поллит READ_REG(0):

| Значение | Кол-во | Вероятная интерпретация |
|----------|--------|--------------------------|
| 0xc5 | 115 | Неизвестно |
| 0xe0 | 18 | Ошибка / конец документа |
| 0xe4 | 3 | Неизвестно |
| 0xc4 | 2 | Документ присутствует |
| 0xe5 | 2 | Неизвестно |
| 0x00 | 2 | Сканирование не начато / сброс |
| 0xb0 | 2 | Неизвестно |
| 0xe1 | 1 | Неизвестно |
| 0xa2 | 1 | Завершение сканирования |
| 0x22 | 1 | Передача данных |
| 0x30 | 1 | Сканирование строки |
| 0xa5 | 1 | Неизвестно |
| 0x17 | 1 | Ожидание / мотор запущен? |
| 0xb1 | 1 | Неизвестно |
| 0xcc | 1 | Неизвестно |

## 7. GL843 Register Map

| Адрес | Имя | Описание |
|-------|-----|----------|
| 0x01 | SCAN | Управление сканированием (bit0=start, bit1=reset) |
| 0x02 | STRPIXEL | Начальный пиксель |
| 0x03 | ENDPIXEL |  |
| 0x04 | DPIHW | Аппаратное DPI (base=1600) |
| 0x05 | STRPIXEL_H |  |
| 0x06 | LPERIOD | Период строки (LPERIOD) |
| 0x08 | DUMMY |  |
| 0x09 | DUMMY_H |  |
| 0x0A | MAXWD |  |
| 0x0B | MAXWD_H |  |
| 0x0C | CCDLMT |  |
| 0x0D | CCDLMT_H |  |
| 0x10 | DPISET | DPI настройка (делитель от base) |
| 0x11 | DPISET_H |  |
| 0x12 | LINCNT | Счётчик строк (4 байта: 0x12-0x15) |
| 0x13 | LINCNT_H |  |
| 0x14 | LINCNT_HH |  |
| 0x15 | LINCNT_HHH |  |
| 0x16 | STEPNO | Шагов мотора на строку |
| 0x17 | STEPSEL | Выбор шага/режим мотора |
| 0x18 | FWDSTEP | Шагов вперёд (low byte) |
| 0x19 | BWDSTEP | Шагов назад |
| 0x1A | FASTNO | Шагов быстрой подачи |
| 0x1B | FSTPSEL |  |
| 0x1C | SCANMOD | Режим сканирования (моно/цвет/lineart) |
| 0x1D | SCANMOD_H |  |
| 0x1E | MTRPWM | Motor PWM |
| 0x1F | FASTPWM |  |
| 0x20 | CHSET | Настройка каналов (1=моно, 3=RGB) |
| 0x21 | DPISET2 |  |
| 0x22 | GAINR | Red усиление |
| 0x23 | GAING |  |
| 0x24 | GAINB |  |
| 0x25 | OFFSETR |  |
| 0x26 | OFFSETG |  |
| 0x27 | OFFSETB |  |
| 0x28 | GMMZR |  |
| 0x29 | GMMZG |  |
| 0x2A | GMMZB |  |
| 0x2C | DATAENB |  |
| 0x2D | DATAENB_H |  |
| 0x2E | EXPR | Red экспозиция |
| 0x2F | EXPG |  |
| 0x30 | EXPB |  |
| 0x31 | EXPR_H |  |
| 0x32 | EXPG_H |  |
| 0x33 | EXPB_H |  |
| 0x34 | EXPDMY |  |
| 0x35 | EXPDMY_H |  |
| 0x36 | TGW |  |
| 0x37 | TGW_H |  |
| 0x38 | TGMODE | TG mode (AFE timing) |
| 0x39 | TGTIME |  |
| 0x3D | MULDMYLN |  |
| 0x3E | MULDMYLN_H |  |
| 0x3F | STAGGER | Stagger линий |
| 0x52 | GMMFFR |  |
| 0x53 | GMMFFG |  |
| 0x54 | GMMFFB |  |
| 0x55 | GMMNRR |  |
| 0x56 | GMMNGG |  |
| 0x57 | GMMNBB |  |
| 0x58 | RGMM_Z |  |
| 0x59 | RGMM_N |  |
| 0x5A | RGMM_F |  |
| 0x5E | SHDOWN0 |  |
| 0x5F | SHDOWN1 |  |
| 0x67 | GAIN4 | Усиление сенсора |
| 0x68 | GAIN4_H |  |
| 0x69 | BITSET |  |
| 0x6A | MOTORCTL |  |
| 0x6B | MOTORCTL_H |  |
| 0x6C | MTRCUR | Ток мотора |
| 0x6D | MTRCUR_H |  |
| 0x6E | FASTCUR |  |
| 0x6F | FASTCUR_H |  |
| 0x70 | HISPD | High-speed настройка |
| 0x71 | HISPD2 |  |
| 0x72 | HISPD3 |  |
| 0x73 | HISPD4 |  |
| 0x74 | DOCJAM | Детектор замятия |
| 0x75 | DOCJAM_H |  |
| 0x76 | MOTMFLG | Флаг мотора |
| 0x77 | MOTMFLG_H |  |
| 0x78 | HISPDFLG |  |
| 0x79 | HISPDFLG_H |  |
| 0x7A | Z1MOD | Z1 modifier |
| 0x7B | Z1MOD_H |  |
| 0x7C | Z2MOD |  |
| 0x7D | Z2MOD_H |  |
| 0x7E | RFHSET |  |
| 0x7F | RFHSET_H |  |
| 0x80 | SCANRESET | Сброс сканирования / лампа |
| 0x81 | MOTORENB | Включение мотора |
| 0x82 | SCANFED | Управление подачей |
| 0x83 | DATAENB2 |  |
| 0x84 | LAMPSTS | Статус лампы |
| 0x85 | CHKVER |  |
| 0x86 | HOMESNR | Датчик home |
| 0x87 | ADFSNR | Датчик ADF |
| 0x8A | DOCSNR | Датчик документа |
| 0x8C | ENBDRAM | Включение DRAM |
| 0x8D | DRAMSEL |  |
| 0x8E | M16DRAM |  |
| 0x9D | GPO0_7 | GPIO выходы 0-7 |
| 0x9E | GPO8_15 | GPIO выходы 8-15 |
| 0x9F | GPO16_23 |  |
| 0xA0 | GPOE0_7 | GPIO output enable 0-7 |
| 0xA1 | GPOE8_15 |  |
| 0xA2 | GPOE16_23 |  |
| 0xA3 | GPI0_7 | GPIO входы 0-7 (кнопка + датчики) |
| 0xA4 | GPI8_15 |  |
| 0xA5 | GPI16_23 |  |
| 0xA6 | SCANCNT | Счётчик сканирований |
| 0xA7 | SCANCNT_H |  |
| 0xA8 | SCANCNT_HH |  |
| 0xA9 | SCANFSH | Статус завершения скана |
| 0xAA | SHDAREA |  |
| 0xAB | CLKSET | Системный клок |
| 0xAC | COMPENB |  |
| 0xAD | TRUEGRAY |  |
| 0xAE | CISSET |  |
| 0xAF | DVDSET |  |
| 0xB0 | MTRTBL |  |
| 0xB1 | MTRTBL_H |  |

## 8. Полная последовательность симплекс-сканирования

### Шаг 1: Инициализация (USB enumeration)
```c
// Стандартная USB энумерация (GET_DESCRIPTOR, SET_CONFIGURATION)
// Затем поллинг: WRITE_REG(0, 0x41) → READ_EXT(0x32) → READ_REG(0)
// Ожидаем 0xC8 (scanner ready)
```

### Шаг 2: Обнаружение бумаги
```c
// При вставке документа READ_REG(0) меняется с 0xC8 на другое значение
// Драйвер отправляет SCAN_CMD FEED для «прикусывания»
gl843_scan_cmd((uint8_t[]){0x01,0x00,0x00,0x00,0x40,0x02,0x00,0x00});
```

### Шаг 3: Конфигурация сканирования (pre-scan)
```c
// Запись регистровых блоков через WRITE_REGBLOCK (bReq=4, wVal=0x0083)
// Основные параметры: DPI, ширина, мотор, экспозиция, усиление
// Затем SCAN_CMD START_SCAN:
gl843_scan_cmd((uint8_t[]){0x01,0x00,0x00,0x00,0x08,0x3B,0x00,0x00});
```

### Шаг 4: Чтение данных (циклически)
```c
while (scanning) {
    // 1. Запросить данные через SCAN_CMD READ:
    gl843_scan_cmd((uint8_t[]){0x00,0x00,0x82,0x00,0x40,0x74,0x00,0x00});
    // 2. Прочитать bulk данные с EP 0x81 (29696 байт на строку)
    gl843_read_bulk(buf, 29696, &bytes);
    // 3. Поллинг статуса:
    gl843_write_reg(0, 0x41);
    gl843_read_ext(0x20);  // банк меняется на 0x20 при сканировании
    status = gl843_read_reg(0);
    if (status == 0xA2) break; // конец сканирования
}
```

### Шаг 5: Завершение
```c
gl843_scan_cmd((uint8_t[]){0x00,0x00,0x82,0x00,0xA8,0x48,0x00,0x00});
// Возврат к idle поллингу
```

## 9. ESP32-S3 Implementation Notes

Пример реализации для ESP-IDF USB Host API:

```c
// gl843_write_reg — запись в регистр 0 (установка косвенного адреса)
esp_err_t gl843_write_reg(uint8_t value) {
    usb_ctrl_req_t req = {
        .bmRequestType = 0x40,
        .bRequest = 0x0C,
        .wValue = 0x0083,
        .wIndex = 0x0000,
        .wLength = 1,
    };
    return usb_host_control_transfer(dev_hdl, &req, &value, NULL);
}

// gl843_read_reg — чтение из регистра 0 (возвращает значение по косв. адресу)
esp_err_t gl843_read_reg(uint8_t *value) {
    usb_ctrl_req_t req = {
        .bmRequestType = 0xC0,
        .bRequest = 0x0C,
        .wValue = 0x0084,
        .wIndex = 0x0000,
        .wLength = 1,
    };
    return usb_host_control_transfer(dev_hdl, &req, NULL, value);
}

// gl843_read_ext — чтение расширенного регистра (банк в bank_addr)
esp_err_t gl843_read_ext(uint16_t bank_addr, uint8_t *value) {
    usb_ctrl_req_t req = {
        .bmRequestType = 0xC0,
        .bRequest = 0x0C,
        .wValue = 0x008E,
        .wIndex = bank_addr,
        .wLength = 1,
    };
    return usb_host_control_transfer(dev_hdl, &req, NULL, value);
}

// gl843_write_regblock — запись блока регистров (пары addr,val)
esp_err_t gl843_write_regblock(const uint8_t *data, size_t len) {
    usb_ctrl_req_t req = {
        .bmRequestType = 0x40,
        .bRequest = 0x04,
        .wValue = 0x0083,
        .wIndex = 0x0000,
        .wLength = len,
    };
    return usb_host_control_transfer(dev_hdl, &req, (uint8_t*)data, NULL);
}

// gl843_scan_cmd — отправка команды сканирования
esp_err_t gl843_scan_cmd(const uint8_t cmd[8]) {
    usb_ctrl_req_t req = {
        .bmRequestType = 0x40,
        .bRequest = 0x04,
        .wValue = 0x0082,
        .wIndex = 0x0000,
        .wLength = 8,
    };
    return usb_host_control_transfer(dev_hdl, &req, (uint8_t*)cmd, NULL);
}

// gl843_read_bulk — чтение данных сканирования (ISP data)
esp_err_t gl843_read_bulk(uint8_t *buf, size_t len, size_t *transferred) {
    return usb_host_bulk_transfer(dev_hdl, 0x81, buf, len, transferred, 1000);
}

// gl843_poll_status — полный цикл поллинга
esp_err_t gl843_poll_status(uint8_t indirect_addr, uint8_t *status) {
    ESP_RETURN_ON_ERROR(gl843_write_reg(indirect_addr), __func__, "write_reg");
    uint8_t dummy;
    ESP_RETURN_ON_ERROR(gl843_read_ext(0x32, &dummy), __func__, "read_ext");
    ESP_RETURN_ON_ERROR(gl843_read_reg(status), __func__, "read_reg");
    return ESP_OK;
}
```
