## Т-24 Все источники с тенями (voxel-world/project#9)

- [ ] Testbed, `--scene=torch-street --torch-walk` и `--scene=torch-crowd`: тени от огней и людей не шумят и не тянут шлейф за идущим факелом.
- [x] Testbed, ступени рельефа у факела: на внутренних углах нет светлых полос ни на месте, ни при движении камеры (сравнить с `--light-shadows=rays --max-light-rays=0 --light-half=0`).
- [ ] Testbed, `--scene=torch-room --torch-view=brazier` и `--scene=torch-crowd --torch-view=slope --time=0`: жаровня (статический свет) и факел (огонь) одинаковой дальности освещают открытый пол примерно одинаково, без яркого пятна у огня.
- [ ] Testbed, `--scene=torch-room`: в закрытом помещении без огней видно только пару вокселей у камеры (`ambient` → `cave reach`).
