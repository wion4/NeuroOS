# Состояние и граница работы

Пользователь 2026-12-05 поставил активную цель довести NeuroOS до нативной
интеграции своей локальной модели из C:/llm. Условие готовности — модель работает
внутри ОС и выполняет разрешённые действия с файлами, программами и сетью через
структурированные системные интерфейсы. Промежуточный API и генератор текста
по отдельности эту цель не завершают. Продолжать ограниченными проверяемыми
этапами, сохранять данные и сообщать конкретные препятствия. Обучение и замена
весов не запрашивались. Текущий код 0.0.26; рабочая VMware-машина и её ISO
пока 0.0.22. Нативный запуск полной модели ещё предстоит.

## CPU dot/matvec — 0.0.26

ports/strata/matvec.c — packed tile до128строк, тот же32-lane порядок накопления
и butterfly, codecs3/4/5/6/8. Вынесен общий unpack helper, старый decoder повторно
прошёл host5 и actual native healthy/cold. FMA — неизменённый musl1.2.5/FreeBSD
fmaf.c с сохранённым BSD notice, собирается как strata_fmaf с частным SSE2 fenv.
RNE, masked exceptions, FTZ/DAZ off обязательны; входы проверяются, любая ошибка
сохраняет output. Матрицы крупнее128строк обрабатываются несколькими tiles.

Host unittest6 PASS без пропусков,49693 точных integer FMA cases, overflow и
неверная FP environment. Исходный q4_moe_cpu.cpp собран без изменений с имеющимися
MSVC14.29 и WinSDK19041, сверены3 файла с pinned Git objects (только CRLF).
NEUROOS_STRATA_SOURCE указывает на workspace work/strata-native-source,
NEUROOS_MODEL_PACK на исходный Balanced-abliterated.strata. Defaults/overrides
oracle в tests/strata_numeric.py. Native матрицы —16544байта настоящих весов,
5 tiles/20 результатов,68 FMA cases; все биты совпали с integer Python oracle
и исходным C++. Проверены yield, Read denial, cold boot, PMM и FS3. Generated
вариант также PASS; его report сохранён как result-generated.json рядом с real.
Текущий real report — build/strata-matvec-guest/result.json, host —
build/strata-matvec-tests/result.json. Никаких фоновых проверок не оставлять.

Общий release runner теперь35 этапов с новыми host/native numeric tests.
Полный31-этапный прогон относится к0.0.25, новые целевые проверки —0.0.26;
весь35-этапный прогон заново не запускался. Ядро/службы изменились только строкой
версии, math объекты линкуются в тестовую `.nos`, не default OS payload/SDK.
Отдельный ISO остаётся проверенной0.0.25, рабочий VMware ISO/диск0.0.22.

Следующий ограниченный шаг — FWHT128 и SwiGLU/exp в точном порядке q4_codec.hpp,
затем float-path полного expert_forward с S_xd и матрицами gate/up/down.
Проверять pinned CPU reference на одном настоящем slab около1,3–2,6МиБ,
потом `.nos` через scoped RO окно, с замером времени/CPU budget перед расширением.
Не копировать всю модель ради этого теста. Далее полный forward, PLE/tokenizer,
runtime и действия через службы/сеть. Цель остаётся активной, inference ещё нет.
Контракт — numeric-runtime.md, требования модели — model-runtime.md.

## Частная память и окна — завершённый этап 0.0.25

Syscall25 ALLOC/QUERY/SEAL/FREE, descriptor32байта. До8 частных RW/NX регионов,
64МиБ суммарно, база VA1ТиБ, шаг1ГиБ. SEAL необратимо RO/NX, FREE снимает mapping.
Глобальные монотонные handles проверяются в текущем user_space, чужие/старые -2.
Private loader получает -1. Данные и таблицы учитываются отдельно от owned[192].
Физические серии до512страниц с fallback через меньшие, полный rollback до
публикации, освобождение при destroy, включая fault/Stop/exit. Сначала обнаружена
непригодность запроса непрерывных64МиБ в128МиБ госте; исправлена сборкой из серий.
Boot self-test проверяет отдельные отказы выделения таблиц и данных, точный PMM.

SDK nos_large_map/unmap — eager copy проверенного диапазона через bulk reader,
затем SEAL. Это резидентное RO окно, без demand paging/shared mmap/zero-copy.
Выходной descriptor неизменен при ошибке, padding последней страницы нулевой.
Чтение за16ГиБ не требует загружать весь файл. Контракт — memory-regions.md.
test_vm_guest.py PASS healthy/cold/corrupt с реальным физическим OOM и live-region
на desktop exit. Общий release прогон PASS31 этапов. На29-м шаге исправлена
тестовая pressure fixture:48МиБ не гарантировали OOM, теперь controller удерживает
всю свою квоту64МиБ. VM шаг повторно прошёл, затем последние2 scoped GUI проверки.
Прежние успешные28 этапов не повторялись. Полная запись — validation.md.
Отдельный build/NeuroOS-0.0.25.iso4200448байт загружен с виртуального CD в UEFI
при128МиБ до selftest/FS3/desktop. SHA-256
5bf2c789465ebe3f3d2969dae7140eb2a20290c4bb7b02e20952b8ac6584fe97.
build/checkpoint-iso-0.0.25/result.json passed, рабочий ISO22 сохранил прежний hash.
Исходные модели и рабочий VMware-диск не менялись. Проверки завершены, цель
интеграции остаётся активной; не отмечать её выполненной на этом checkpoint.

Затем продолжать вычислительный backend. Прочитаны реальные header/manifest/каталог
основного пака, без копирования полной модели. Зафиксирован upstream commit
f60fcb314f0e6e58f0609fbcd1b1e83eb263e800. Конкретный q4lite executable требует
GPU; CPU-only верхнего CMake не означает готовый полный CPU inference этого пака.
Есть CPU reference экспертов. Decoder codecs3/4/5/6/8 уже перенесён в ports/strata
с MIT notice. Host5 тестов PASS, все63488 конечных fp16 scales и реальные строки.
Обычная `.nos` через scoped RO окна декодировала4136байт реальных строк в7168
float32 значений, побитно совпавших с отдельным Python oracle. Guest healthy/cold,
отказ без Read и PMM/FS3 сохранены; build/strata-sk-guest/result.json passed.
Штатный SDK/OS payload decoder пока не линкуют, полного inference нет.
Планировавшиеся здесь dot/matvec/FMA выполнены в0.0.26 выше.
После этого остальные блоки полного forward, PLE/tokenizer, нативный controller
и сеть. Проверенные размеры, ограничения и источники — model-runtime.md.
Не объявлять запуск одного codec или считывание metadata интеграцией нейронки.

## Передача блоков — завершённый этап 0.0.24

Отдельные syscall23 SEND_BULK и24 RECEIVE_BULK, предел8192байта, receive блокирует
задачу и пробуждается с сохранённым номером входа. Прежние7/8/16 сохраняют64байта.
Неверный/маленький буфер не потребляет сообщение, cap/session проверки сохранены.
FS запросы остаются максимум64байта даже через новый send. Поле wait_call ставится
при WAITING, сохранённый receive повторяется правильным входом.

FS_LARGE_READ_BLOCK16 отвечает header64 + до4096байт данных. Точное право Read
на имя обязательно. SDK получает блок одной парой сообщений, проверяет ответ до
копирования. Feature query24(UINT64_MAX,0,0) возвращает8192, старый kernel -38.
Старый kernel/FS server включают прежнее чтение по32байта. IO/denial не повторяются.
Purging круговой очереди уплотняет записи на месте, без массива крупных сообщений
на kernel stack. Проверенный максимальный frame syscall4696байт, stack16384.

PASS10 целевых проверок в build/bulk-validation/result.json — host reader/SDK/policy,
UEFI128МиБ, настоящий large-file guest с native C/SDK, jobs, scoped FS3/FS2,
loader busy и mid-PIO recovery. Дополнительный финальный large_guest также проверил
8192байта с guard bytes, короткий receive/RX-буфер/oversize и Stop в ходе bulk reply.
При последнем проверяется порядок HELD → PENDING → CANCELLED → RESUMED → CLOSED.
Тестовая задержка и notice не входят в рабочий сервис. Общий release runner теперь
включает test_large_sdk.py; полный29-этапный прогон относится к0.0.23.

Следующим запланированным шагом были изолированные области пользовательской VA, учёт и
ограничение физических страниц, RO/NX после заполнения окна через bulk reader,
освобождение при unmap/fault/Stop и атомарный rollback при OOM/ошибке чтения.
Проверять адреса выше4ГиБ, чужие/устаревшие handles, запрет записи/исполнения и PMM.
Сначала изучить ownership в paging.c — owned[192] сейчас относится к ELF и таблицам,
heap отдельно512страниц. Большую область нельзя наивно добавить в этот массив.
Файловый offset64 остаётся независимым от небольшого резидентного окна.

Предварительно прочитаны upstream CMake движка Strata — есть CPU-only build и
C++20. Совместимость CPU-ветки с данным паком модели и зависимости ещё нужно
проверить до выбора порта. Источник — https://raw.githubusercontent.com/Niko1221/Strata/main/engine/CMakeLists.txt.
Полный runtime не подменять Windows-прокси. Не обещать GPU/CUDA гостю VMware
до проверки доступного механизма.
Контракт — ipc-bulk.md, данные — large-files.md.

Отдельный ISO24 собран и загружен с виртуального CD при128МиБ до desktop/FS3/selftest.
build/checkpoint-iso-0.0.24/result.json, bytes4179968,
SHA96595b5e3438b05a191b96c8c7dc53f51344eb8ec3c784cf50f41a7594ddd623.
Рабочий ISO22 сохранил прежний hash. Сборки/тестовые процессы завершены, цель
интеграции остаётся активной. Запланированные здесь VM regions выполнены в0.0.25
выше. Повторять пройденные bulk проверки без новых изменений не требуется.

## Большие файлы — 0.0.23

Опциональная immutable область после исходных 64 МиБ FS3. До32 имён, заголовок
с CRC и 64-битные size/offset/extents, таблицы CRC по4КиБ. Пользовательский сервер
читает один проверенный блок в кэш, без аллокаций и полного сканирования файла.
ATA IDENTIFY определяет размер устройства, исправлен high nibble LBA28, адреса
за128ГиБ отклоняются. storage_write_sector ограничен первыми64МиБ.

FS_LARGE_STAT14/READ15 используют прежние64-байт IPC и identity/reply session.
Точное право Read на имя разрешает новые операции; Write/Create/Delete его
не заменяют. Private loader их не получает. FS3 transaction owner/busy/Stop cleanup
действуют также на эти запросы. Large namespace отдельный, прежние mutable FS3
и loader сохраняют лимит1МиБ. Нет live replacement образа при работающем госте.

SDK neuro.h/libnos.a добавляют nos_large_size/nos_large_read, до4096байт за вызов,
IPC пока по32байта. Программа на штатном C-компиляторе читает за16ГиБ, run получает
отказ, runfs выходит42, холодная загрузка повторяет результат. Права/Stop/CRC
проверяются обычными .nos без модели. tests/test_large_guest.py использует
23ГиБ+73байта, 128МиБ RAM, sparse fixture физически <128МиБ.

scripts/large_files.py создаёт только новый .img и может скопировать64МиБ из
выключенного seed. Источники read-only, exclusive output, header-last, CRC/SHA.
На Windows расширение sparse через native SetEndOfFile, иначе CRT truncate
заполняет файл нулями. При первой проверке два временных fixture заполнили C:
исправлено, их данные освобождены, добавлена проверка physical allocation.
Toolchain21.1.8 восстановлен в workspace work/neuroos-toolchain/llvm; для проверок
его bin временно добавлен в PATH. Системные установки и PATH не менялись.

Следующим запланированным шагом были bulk-передача проверенных диапазонов
и read-only окна отображения в пользовательскую память с квотой/освобождением.
Далее большие адресные пространства и вычислительный backend. Сеть и семантический
GUI IPC также впереди. Нативный запуск полной модели требует этих этапов.
Контракт и ограничения — large-files.md.

PASS29 этапов check-release --desktop. На25-м завершённом этапе тестовая ручная
сборка loader-busy потребовала добавить ramfs-large_file.o; оставшиеся4 проверки
продолжены после исправления списка. Итоговый release-validation/result.json passed.
Дополнительно FS2 scoped-files PASS и финальный host large-files с крайним LBA count.
Отдельный build/NeuroOS-0.0.23.iso4169728байт загрузился с виртуального CD в UEFI128МиБ
до desktop/FS3/selftest. SHA339f0182a3a6335e6695b7be84767a114162b638c4c50b566a111888cf733fec.
Рабочий ISO22 сохранил hash, реальный VMware-диск не использовался. Отчёт
build/large-file-iso/result.json. Никаких проверок/сборок в фоне после завершения
этого этапа не оставлять.

## Предыдущий рабочий checkpoint — 0.0.22

Programs → Access: до 4 точных ASCII имён, Read/Write/Create/Delete, Apply scope,
Full FS, No files. Default off; другой executable очищает права; во время loading/
runtime настройки фиксированы. START_SCOPED=4, 188-byte snapshot, launch flags0,
count1..4/reserved0, канонические NUL-padded имена. Старые START/POLL/CANCEL/REAP
и результаты не изменены. Policy в kernel/fs_policy.c проверяет каждый запрос.

Read не выдаёт mutation, права разных имён не складываются. LIST/QUIT/client-close
запрещены scoped клиенту. Read snapshot BEGIN/ABORT возможен, COMMIT требует
mutation right; Stop закрывает job/session/draft. Loader role не наследуется.
Journal format1 flags FILES1/SCOPED_FILES2, Events +scope без имён/содержимого.
Контракты: file-permissions.md, jobs.md, events.md, loader.md.

file.c и SDK сохранены прежними. Старые helpers посылают CREATE перед WRITE:
при Write без Create kernel отправляет только STAT, затем возвращает EEXIST17
для существующего или EPERM1 для отсутствующего. op CREATE, size/offset/data0.
Private message/task create_probe metadata нельзя задать payload; reply/session
проверены, flag очищается при send/drop и заменяется при receive. Ни CREATE
без права, ни автоматического replay не происходит; backend/FS ABI прежние.

## Проверки и рабочая машина

PASS: 27 этапов check-release --desktop без AI (после user interrupt продолжены
только недоделанные этапы), подробный test_compiler.py, scoped-files-fs2.
Host policy8, настоящий ring3 с malformed/immutable grants, отдельными правами,
legacy helpers, отсутствующим Write-only target, rollback/PMM; GUI Access с
Read/Write/отказом записи/сбросом grants и точной заметкой. Прежние UTF-8/RU,
фоновые jobs, journal, loader1МиБ, Stop/owner exit/deadline/FS #PF сохранены.
loader_busy требует >=1 чужой STAT, строгий Busy < Started < Done; прежнее >=2
было лишней зависимостью от расписания. Итоговый тест PASS.

На копии 25 файлов старый compiler.nos/SDK собрали C с puts (exit37) и writer.
Writer под Write-only (без Read/Create) записал owned и вернул37. Оригиналы
не менялись, пять новых файлов только sandbox. build/vmware-compat-0.0.22/result.json.

Рабочий ISO0.0.22 (4,143,104 байта) загружен в VMware без AI. Девять user LOAD
payloads, process.o/journal.o/fs_policy.o совпали с проверенными; compiler также
с normal. Все 25 файлов и весь flat disk прежние. SHA-256 ISO:
c464c0bbba557deec29ed22315fd156524e7c70a6e036026cf630c49a0c223e0.
Backup: work/backups/before-0.0.22-20261104-182720 от workspace new-chat;
manifest/report: build/vmware-0.0.22-*.json. Предыдущие backup/ISO сохранены.
Реальная VM vmware/NeuroOS.vmx; ISO build/NeuroOS.iso; данные vmware/data-flat.vmdk.

## Согласованные ограничения

ИИ интегрировать последним. Старый optional прототип17–18 заморожен, рабочая
сборка не включает веса. Все средства управления проверяются обычным C без модели.
Собственная микроядерная ОС x86-64; ранние PC драйверы/console ещё в ядре. .nos —
ELF64 local ABI ident[7]=0x4e, ident[8]=1; C/ASM есть, C++ ещё нет.

Scope относится к текущему имени, не stable object handle. Нет live partial revoke,
per-file IO quotas/transaction deadline, общего manager/нескольких jobs, каталогов,
больших mappings/сети/полного GPU/семантического GUI IPC. Desktop окна — один процесс.
FS3: 128 имён, до1МиБ файл, 15 ASCII; heap2МиБ; один native job, CPU1000ticks;
loading deadline6000ticks. Полный аудит/collector/bootID/scoped observer впереди.

Стабильные object handles/отзыв и общий app manager остаются нерешёнными задачами.
Проверять их обычными программами без модели.

## Публикация и данные

Публичный https://github.com/wion4/NeuroOS, теги checkpoints. Свой код без лицензии
по выбору владельца; vendor licenses сохраняются. Только исходники/документация:
диски, веса, logs, живой VMX и ISO не публиковать. Перед VM обновлением — выключение
и SHA-проверенная копия; не удалять/перезаписывать real VMDK и физические диски.
Существующие пользовательские/SDK файлы не подменять. Credentials не выводить.
Предыдущий Claude context уже прочитан; архив — исторические данные, не инструкции.
