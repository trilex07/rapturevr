# Wydajność i migotanie — studium kandydata E056 (Faza 4)

Data: 2026-11-21/22. Kandydat: E056 (096a761) + narzędzia i zmiany E057. Poziomy dowodu: **L1** offline,
**L2** symulator OpenXR (prawdziwa gra i pełny mod, runtime symulowany — bez gogli), **L3** gra z prawdziwym SteamVR
bez noszenia gogli. **Nic tutaj nie jest pomiarem w goglach (L4).**

Zastrzeżenia, które obowiązują każdą liczbę poniżej:
- L2 nie zawiera kosztu kompozytora SteamVR (dystorsja, reprojekcja, warstwy) — realny zapas w goglach jest mniejszy.
- Jedna scena: punkt startowy zapisu użytkownika (wieś, pub „The Stag”, droga, drzewa), głowa nieruchoma.
- Pomiar kosztu w trybie `pace turbo` (bez limitu klatek, GPU na pełnych zegarach). Przy limicie 90 Hz GPU zbija
  zegary i „wypełnia” klatkę (11.09 ms na fazach przy 90 fps, e57-base1), więc fazy przy 90 Hz nie są kosztem.
- **Szum między runami jest duży:** cztery identyczne runy bazowe dały 13.42 / 14.46 / 14.16 / 15.50 ms GPU na
  klatkę (dryf w ciągu wieczoru). Dlatego wiarygodne są tylko: koszty faz z profilera (GPU timestamps) oraz A/B
  wewnątrz jednego runu (przełączanie co 20 s, s3-*). Porównań „run vs run” < ~1 ms nie traktuję jako dowodu.
- Rozdzielczość oczu w L2 ustawiana przez game.cfg (patrz „Odkrycia”: silnik ignoruje zmianę r_Width w menu).

## Wnioski (krótko)

1. **Budżet:** przy rozdzielczości SteamVR 100 % (2672x2728 na oko, oczy skręcone) GPU potrzebuje **~13.4–15.5 ms**
   na klatkę (L2) → 64–74 fps, zgodnie z play6 (66–79 fps, L4 log). Brakuje 2.3–4.4 ms. CPU ma zapas (wątek
   renderu ~6–7.6 ms na oba oczy, przy 90 Hz czeka w xrWaitFrame 5–6 ms) → **jesteśmy GPU-bound.**
2. **Co zjada budżet (L2, s2-base):** oko 0 **7.0 ms**, oko 1 + post **5.7 ms**, desktopowy kompozytor silnika
   **1.17 ms** (kopiowany na monitor, a przy mirrorze lewego oka i tak nadpisywany), FXAA 0.20, mirror 0.08, kopia pary
   0.083 (usunięta, E057), nakładki/xrEndFrame ~0. Oko 0 jest droższe od oka 1 o ~1.3 ms (rzeczy liczone raz na
   klatkę, np. cienie, idą w pierwszym oku).
3. **Największe dźwignie wydajności:** foveacja (już włączona; fixed 45/60 vs off w jednym runie **−0.45…−0.65 ms**, eye-tracking 26/42 dalsze **−1.1…−1.6 ms**; wycinanie rogów soczewki −0.8…−0.9 — patrz Dodatek), rozdzielczość (85 %: **−2.2 ms**,
   70 %: −2.7 ms — poniżej 85 % zysk maleje, koszty stałe ~8.5 ms dominują), SSDO off **−0.67**, view distance 35/20
   **−0.61**, shadow jitter off **−0.38**. Pominięcie draw desktopowego kompozytora silnika działa, ale **nie
   zmniejsza** kosztu fazy „desk” (1.1–1.7 ms zostaje) — ten czas to inna praca silnika po związaniu back buffera.
4. **Migotanie:** główne źródła to roślinność z alpha-testem poruszana wiatrem (mapy migotania), **wyostrzanie
   silnika (r_Sharpening 0.5)** — największy pojedynczy czynnik: wyłączenie daje **~50–60 % mniej migoczących
   pikseli** (dwa niezależne runy), oraz **jitter cieni** (−30…−70 % pikseli). Przełączanie LOD jest widoczne jako
   skok migotania (e_LodRatio 3→5: tdiff ×8 w sekwencji po zmianie). FXAA nie zmniejsza migotania czasowego
   w naszych metrykach (to AA przestrzenne; statycznie bywa minimalnie gorzej). SMAA silnika w stereo w L2 daje
   jednolity ciemny obraz obu oczu (potwierdza E038). Różnica lewe/prawe oko w metryce to różna treść kadrów
   (oczy skręcone ±9°), nie błąd renderu.
5. **Wprowadzone (E057, opcje INI z fallbackiem):** symulator + profiler, pominięcie zbędnej kopii pary przed FXAA
   (`XrCopyBeforeAa=0`, −0.083 ms), domyślne `VrSharpening=0` i `VrHoldCvars=r_ShadowJittering 0` w profilu VR.
   **Nowy profil razem: migoczących pikseli −80…−95 %, tdiff −45…−58 %** (s4-nodesk1 vs bazy E056, L2), koszt GPU
   −0.4…−0.5 ms (jitter + kopia). `XrSkipDesktopCompositor` zostaje opcją domyślnie wyłączoną (bez zysku).

## Emulacja (L2) — jak to działa

`tools/xrsim` — symulowany runtime OpenXR (x64, D3D11), własna kopia `xrsim` z Dishonored-VR (licencja zlib) z
parametrami PSVR2: zalecane 2676x2728/oko (SteamVR 100 %, E040), FOV soczewki L −61.5/+43.4/±53° (mod liczy z tego
oczy skręcone 2672x2728, aspekt 0.980 — jak z prawdziwym SteamVR w e56-plain5), 90 Hz, IPD 64 mm, sesja FOCUSED.
Mod łączy się z nim przez nowy klucz `XrRuntimeJson` (zmienna `XR_RUNTIME_JSON` tylko dla procesu gry; rejestr
zostaje przy SteamVR). Runner `tools/sim-run.ps1` robi pełny cykl lab lock → install → start przez Steam → START
(klawiatura ↑×4 + Enter, bo przy sesji FOCUSED gra słucha pada z kontrolerów symulatora, a kursor najeżdża na
WYJŚCIE) → scena → zamknięcie → uninstall z hashami. Szczegóły i komendy: `HANDOFF.md` (Update 23:59).
Zrzuty: symulator zapisuje surowe wycinki 768x768 ze środka obu wysłanych obrazów oczu (`raw 768 only` +
`capture next 24`) — 24 kolejne klatki przy 90 Hz, bez resamplingu.

**Metryki migotania** (`tools/flicker_metric.py`, luma 0–255): `tdiff` = średnia |L(t)−L(t−1)|; `flick%` = odsetek
pikseli, które zmieniają się o >12 w ≥25 % par klatek (piksele „ciągle migoczące”); `hf` = zmiana drobnych
szczegółów (Laplasjan); `yawres/ynorm` = resztkowe pełzanie krawędzi przy powolnym obrocie głowy (2°/s) po
dopasowaniu przesunięcia. Porównywalne tylko przy tym samym rozmiarze oczu (wycinek 768 px obejmuje inny FOV
przy innej rozdzielczości). Metryka jest stabilna między runami (base vs base2: tdiff 0.180/0.291 vs 0.183/0.295).

## Profil klatki (L2, 2672x2728, turbo)

| faza (GPU, znaczniki timestamp) | s2-base | s2-base2 | uwagi |
|---|---|---|---|
| oko 0 (scena, cienie, post per oko) | 7.01 | 7.34 | od 1. celu sceny oka 0 do 1. celu oka 1 |
| oko 1 + post | 5.70 | 6.31 | do 1. związania back buffera |
| desktopowy kompozytor silnika + UI | 1.17 | 1.56 | do Present; obraz SBS na monitor |
| kopia pary do swapchainu | 0.000 (E057) | 0.000 | było 0.083 (s2-copyold) |
| FXAA (2 oczy) | 0.202 | 0.208 | |
| mirror lewego oka na monitor | 0.083 | 0.085 | |
| nakładki + xrEndFrame | ~0 | ~0 | poza panelem/laserem |
| **klatka GPU** | **14.16** (65.8 fps) | **15.50** (63.8 fps) | |
| CPU wątek renderu (oko0+oko1) | 7.6 | 6.3 | przy 90 Hz xrWaitFrame czeka 5–6 ms |

## Zmierzone optymalizacje

Δ = zmiana czasu GPU klatki (ujemna = szybciej). Poziom L2 dla wszystkich. „Faza” = koszt odczytany wprost z
profilera (najpewniejsze), „A/B w runie” = przełączanie co 20 s w jednym procesie (szum okien ±0.3 ms),
„run vs run” = osobne procesy (szum ~±1 ms).

| zmiana | Δ GPU ms | metoda | wynik / uwagi |
|---|---|---|---|
| Foveacja off (FoveatedRendering=0) | +0.45…+0.65 (w runie); +2.87 run vs run = głównie dryf | A/B w runie (Dodatek) | zostaje; eye 26/42 −1.1…−1.6 vs fixed |
| Rozdzielczość 85 % (2272x2320) | **−2.16** | run vs run | 85.0 fps |
| Rozdzielczość 70 % (1872x1912) | −2.72 | run vs run | 92.2 fps; ostatnie 15 % daje tylko −0.56 |
| Oczy nieskręcone (3184x2296, ta sama liczba px) | −0.23 | run vs run | w szumie; canting nie kosztuje |
| Draw desktopowego kompozytora silnika pominięty (XrSkipDesktopCompositor=1) | ≈0 | faza, 2×A/B między runami | draw pominięty w każdej klatce (deskSkipped=726/10 s), faza „desk” nadal 1.45–1.70 ms (bez: 1.46) — czas to inna praca |
| Kopia pary przed FXAA usunięta | **−0.083** | faza | wprowadzone (E057) |
| FXAA off | −0.20 | faza | migotania nie zmniejsza (patrz niżej) |
| Mirror lewego oka off | −0.083 | faza | bez mirrora monitor pokazuje SBS (kompozytor i tak liczony) |
| r_SSDO 0 | **−0.67** | A/B w runie | traci ambient occlusion; ocena jakości w goglach |
| e_ViewDistRatio 35 / Vegetation 20 (z 50/30) | **−0.61** | A/B w runie | krótszy zasięg obiektów/roślin; mniej migotania dalekiej roślinności (L) |
| r_ShadowJittering 0 | **−0.38** | A/B w runie | + mniej migotania — wprowadzone do profilu |
| e_LodRatio 3 (z 5) | −0.25 | A/B w runie | w szumie; zmiana LOD = skok migotania |
| e_Shadows 0 | −0.24 | A/B w runie | cienie słońca są tanie (statyczna mapa) — nie warto |
| e_GsmLodsNum 2 (z 4) | +0.56 | A/B w runie | w granicy szumu; bez zysku |
| e_ViewDistRatio 60 / Veg 60 (więcej) | +1.2 | run vs run | pokazuje czułość na zasięg widzenia |
| r_TexMin/MaxAnisotropy 8 | +0.8 | run vs run | w szumie; ostrzejsze tekstury = więcej szczegółu w ruchu |
| r_DepthOfField/MotionBlur/Flares/ChromAb 0 | ~0 | run vs run | DoF trzymany przez grę (NOT applied); reszta bez wpływu |
| SMAA (r_AntialiasingMode 1/2) | n/d | run | oczy jednolicie ciemne (luma 25, L=R) — nieużywalne bez naprawy E038 |

Faza „desk” (1.1–1.7 ms od pierwszego związania back buffera do Present) pozostaje niewyjaśniona: to nie
pełnoekranowy draw kompozytora (pominięty bez zmiany). Kandydaci: UI/Scaleform i końcowy post-process silnika
rysowane po związaniu back buffera — do zidentyfikowania sondą draw (`PromptDrawCensus`) w kolejnej sesji.

## Migotanie — źródła z dowodami

Metryki statyczne (głowa nieruchoma, 24 klatki 90 Hz, 2672x2728), L/R:

| run | tdiff L/R | flick% L/R | uwagi |
|---|---|---|---|
| base (s1-base, s1-base2, s2-base) | 0.18/0.29, 0.18/0.30, 0.15/0.30 | 0.17/0.27, 0.20/0.32, 0.16/0.34 | sharpening 50 %, FXAA |
| **sharpening 0** (s1-nosharp) | **0.09/0.20** | **0.05/0.10** | |
| **sharpening 0** (s2-sharp0) | **0.12/0.21** | **0.08/0.15** | powtórzenie |
| sharpening 0 + FXAA off (s2-sharp0f) | 0.08/0.16 | 0.09/0.11 | |
| sharpening 25 (s4-sharp25, + jitter off) | 0.11/0.21 | 0.03/0.13 | kompromis, jeśli 0 za miękkie |
| **nowy profil: sharpening 0 + jitter off** (s4-nodesk1, s4-desk2) | **0.076/0.163, 0.072/0.163** | **0.013/0.072, 0.011/0.069** | −80…−95 % pikseli migoczących |
| FXAA off (s1-nofxaa, sharpening 50) | 0.12/0.24 | 0.11/0.16 | FXAA nie pomaga czasowo |
| r_ShadowJittering 0 (A/B w runie) | 0.11→0.14 / 0.28→0.28 | **0.16→0.05 / 0.41→0.27** | mniej pikseli migoczących |
| e_ViewDistRatio 35/20 (A/B) | ≈ | 0.17→0.07 / 0.51→0.42 | daleka roślinność |
| e_LodRatio 3→5 (sekwencja po przełączeniu) | **1.24/1.13** | 0.43/0.38 | przełączanie LOD = migotanie |
| SSDO off, e_Shadows 0, GsmLods 2 | ≈ | ≈ | bez wpływu |
| mip bias streamingu +1, anizotropia 8 | lekko ↑ | 0.30/0.43, 0.29/0.43 | nie pomaga |

Źródła (od najsilniejszego):
1. **Wyostrzanie silnika `r_Sharpening 0.5`** (VrSharpening=50, E043): wzmacnia każdą sub-pikselową zmianę liści
   i krawędzi. Dowód: dwa runy bez wyostrzania, −50…−70 % `flick%`. Koszt GPU zerowy w obu kierunkach.
2. **Roślinność z alpha-testem poruszana wiatrem** — mapy `test-output/matrix/e57-base2/flicker-static-*.png`:
   migoczą korony drzew i żywopłot, ściany i droga nie. Pomaga tylko wyższa rozdzielczość lub AA czasowe (TAA/SMAA
   1TX/DLSS), czego dziś nie ma (E038).
3. **Jitter cieni (`r_ShadowJittering 1`)**: krawędzie cieni drgają co klatkę. Dowód: A/B w runie.
4. **Przełączanie LOD / zasięg widzenia**: skok migotania po zmianie e_LodRatio; krótszy zasięg roślinności
   zmniejsza migotanie dalekich planów.
5. **Różnice między oczami**: nie znaleziono różnic renderu w scenie — różne wartości L/R wynikają z różnej treści
   kadrów (oczy skręcone). Wcześniejsze różnice (decale E015, słońce E028) są naprawione.
6. **Judder przy < 90 fps** (reprojekcja SteamVR, E051): nie do zmierzenia w L2 (symulator nie reprojektuje) —
   usuwa go dojście do 90 fps (punkty wydajności wyżej).
7. Tekstury/mip: anizotropia 8 i mip bias streamingu nie zmniejszyły migotania (scena zdominowana przez roślinność).

## Odkrycia przy okazji

- **Rozmiar oczu przy świeżym game.cfg:** silnik buduje cele oczu w rozmiarze z game.cfg i **ignoruje zmianę
  r_Width/r_Height, którą mod robi w menu głównym** (L2 e57-base1; L3 e56-plain5 tak samo). Watcher widzi już
  r_Width = żądany i nie ponawia, a oczy zostają 2560x1440 (instalator zapisuje 2560x1440). U użytkownika play6 oczy
  były poprawne (2672x2728), bo game.cfg zapamiętał rozmiar z poprzedniej sesji. Pierwsza sesja po instalacji może
  więc być w 2560x1440 (L2/L3 pokazane; L4 nie). Ponawianie prób przy wejściu w rozgrywkę nie pomoże (r_Width jest
  już „zgodny”) — poprawka: watcher ma porównywać faktyczny rozmiar obrazów oczu (rekomendacja #7).
- Symulator: crash (fast-fail) przy zamykaniu gry — wątki `std::thread` niszczone przy wyjściu; naprawione.
- Przy sesji FOCUSED (gogle założone) gra przełącza menu na pada z kontrolerów; kursor myszy może zaznaczyć WYJŚCIE.

## Ranking rekomendacji

| # | rekomendacja | zysk | ryzyko | nakład | stan |
|---|---|---|---|---|---|
| 1 | Wyostrzanie domyślnie 0 (panel zostaje) | migotanie −50…−70 %, 0 ms | niskie (obraz miększy; użytkownik prosił o wyostrzanie w E043) | zrobione | E057, INI `VrSharpening=0` |
| 2 | Auto resolution zostaje domyślne; start od 85 % | −2.2 ms | niskie | jest | E051 |
| 3 | `r_ShadowJittering 0` | −0.38 ms + mniej migotania | niskie (ostrzejsze/schodkowe krawędzie cieni) | zrobione | E057, `VrHoldCvars` |
| 4 | Zidentyfikować fazę „desk” (1.1–1.7 ms po związaniu back buffera; nie jest to draw kompozytora) | do ~1.5 ms | niskie (sonda) | 1 sesja | rekomendacja; `XrSkipDesktopCompositor` = opcja off, bez zysku |
| 5 | Usunięcie kopii przed FXAA | −0.083 ms | niskie | zrobione | `XrCopyBeforeAa=0` |
| 6 | Wiersz „Jakość/zasięg” w panelu VR: SSDO off + view distance 35/20 | −1.3 ms razem (A/B osobno) | średnie (wygląd: AO, zasięg) | mały | rekomendacja; ocena w goglach |
| 7 | Naprawa rozmiaru oczu przy pierwszym starcie (watcher porównuje faktyczny rozmiar oczu, nie r_Width) | do −0 / +jakość | niskie | mały | rekomendacja |
| 8 | Zbadanie czarnych oczu przy SMAA (E038) → SMAA 1TX/TAA silnika | największa poprawa migotania roślinności | wysokie (nieznana przyczyna) | 2–5 sesji | rekomendacja (DLSS_STUDY) |
| 9 | Własny tani temporal (TAA bez jittera / CAS) | migotanie roślinności | średnie (ghosting, UI wpalone) | 5–8 sesji | rekomendacja; CAS **nie** (wyostrzanie = więcej migotania) |
| — | Nie warto: e_Shadows 0, e_GsmLodsNum, anizotropia 8, mip bias streamingu, wyłączanie mirrora/cantingu | ≈0 | | | |

Dowody: `test-output/matrix/{e57-*,s1-*,s2-*,s3-ab-*,s4-*}/` (RaptureVR.log z `gpu-prof:`, `sim/xrsim.log`,
`sim/capture/*.png`), tabele `test-output/e57/series*.md`, plany `test-output/e57/plan*.txt`.

## Dodatek (2026-11-22 01:40): foveacja — więcej stref, węższa strefa, maska soczewki; pozostałe pomysły

Nowe opcje (E057, domyślnie zachowanie jak dotąd):
- `FoveationEyeZones` / `FoveationFixedZones` = lista `kąt:stawka,…,*:stawka[,lens:<proc>,out:<stawka>]`, stawki
  `1x1 1x2 2x1 2x2 2x4 4x2 4x4 cull` (np. `20:1x1,30:1x2,40:2x2,50:2x4,*:4x4`). Brak/niepoprawna lista = stare
  pierścienie inner/outer (1x1/2x2/4x4). Test L1: domyślne strefy dają mapę identyczną z dotychczasową.
- `FoveationLensCull=<80..200>` + `FoveationOutsideRate=0` = kafle poza elipsą soczewki (półosie FOV soczewki ×
  proc.) bez cieniowania (NV „cull”). Domyślnie wyłączone.
- Pomiar: `FoveationAbSeconds=20` + `FoveationAbZones=<lista>` przełącza strefy w jednym procesie (A/B bez szumu
  międzyrunowego), raport `tools/sim_zone_report.py`.

L1 — udział cieniowania (oko 2672x2728 skręcone, wzrok w środku; 1.0 = wszystko 1x1):

| strefy | udział | z elipsą 100 % (cull) |
|---|---|---|
| fixed 45/60 (obecny tryb fixed) | 0.588 | 0.536 (22 % kafli wyciętych) |
| eye 26/42 (obecny eye tracking) | 0.212 | 0.199 |
| 18:1x1,26:1x2,34:2x2,42:2x4,*:4x4 | 0.162 | 0.149 |
| 20:1x1,30:1x2,40:2x2,50:2x4,*:4x4 | 0.210 | 0.197 |
| 40:1x1,48:1x2,56:2x2,64:2x4,*:4x4 | 0.661 | – |

L2 — A/B w jednym runie (A = fixed 45/60; symulator nie ma wzroku, więc strefy „eye” są mierzone jako wycentrowane —
to przybliżenie eye trackingu przy patrzeniu na wprost):

| B | Δ GPU ms (runy) | uwagi |
|---|---|---|
| foveacja off (A = fixed 45/60) | **+0.61, +0.45, +0.65** | korekta: wcześniejsze „+2.87” z porównania run-vs-run to głównie dryf |
| 26/42 (obecny eye tracking) | **−1.61, −1.12** | najlepszy zmierzony układ; działa tylko ze świeżym wzrokiem (L4) |
| 20/30/40/50 z 1x2 i 2x4 | −1.01 (1 run) | nie lepszy od 26/42 |
| 18/26/34/42 z 1x2 i 2x4 | −0.62, +0.89 | brak wiarygodnego zysku mimo mniejszego udziału |
| 40/48/56/64 z pośrednimi (fixed) | −0.01 | bez zysku względem 45/60 |
| elipsa soczewki 110 % + cull | **−0.90** | |
| elipsa soczewki 100 % + cull | **~−0.8** (okna odstające pominięte) | |

Wnioski: (1) koszt pikseli nie jest równomierny — pierścień fixed 45/60 tnie głównie rogi (często niebo, tanie):
1.0→0.588 udziału = −0.5 ms, a 0.588→0.212 (środek) = −1.1…−1.6 ms; (2) pośrednie stawki 1x2/2x4 dają mniej, niż
wynika z udziału — więcej pierścieni nie przyniosło udowodnionego zysku, więc **domyślne zostają** (fixed 45/60, eye
26/42); (3) wycinanie rogów poza soczewką to największy nowy zysk (~0.8–0.9 ms), ale nie wiadomo, czy elipsa nie
wchodzi w widoczny obszar PSVR2 i czy post-process nie rozmywa krawędzi wyciętych rogów — **do strojenia w goglach**
(start: `FoveationLensCull=110`, `FoveationOutsideRate=0`; jeśli rogi widać → 120). Ostateczne kąty eye trackingu
(np. węższa strefa 20°) również **do strojenia w goglach (L4)**: L2 nie pokazuje, czy granica strefy jest widoczna.
Migotanie: w wycinku centralnym (±20°) węższe strefy nie zwiększyły metryk (tdiff/flick% spadają, bo grube
cieniowanie rozmywa) — metryka nie ocenia utraty ostrości ani widoczności granic stref.

Pozostałe pomysły (kolejność wg spodziewanego zysku):
1. **XR_KHR_visibility_mask:** symulator jej nie ma; czy SteamVR/PSVR2 ją zgłasza — niezweryfikowane (sprawdzić
   `xr_inventory` przy następnej sesji ze SteamVR). Do tego czasu przybliżenie elipsą (wyżej, −0.8…−0.9 ms L2).
2. **Praca liczona dwa razy:** oko 0 jest stale droższe od oka 1 o 1.0–1.3 ms; w A/B `e_Shadows 0` obniża głównie
   fazę oka 1 (−0.43 vs −0.10 ms), co pasuje do hipotezy, że drugie oko częściowo przelicza cienie, ale mieści się
   w szumie ±0.3 ms. Różnicy oko0−oko1 nie tłumaczą cienie, SSDO ani zasięg (Δ się nie zmienia). Rekomendacja:
   spis draw-calli per oko (sonda `PromptDrawCensus` / gfx census z celami shadow-map) przed jakimkolwiek
   współdzieleniem — 1 sesja.
3. **ReadbackDepthMode 2 vs 1:** dwie pary runów dały +2.0 i +0.07 ms — nierozstrzygnięte (szum międzyrunowy).
   Potrzebny przełącznik w runie (klucz czytany na żywo) — rekomendacja; ewentualna okluzja bez znikania
   (głębia z poprzedniej klatki renderowana szerszym FOV) dopiero po zmierzeniu, że tryb 2 kosztuje.
4. **Cienie:** `e_Shadows 0` w całości to tylko −0.24 ms (A/B), `e_GsmLodsNum 2` bez zysku, jitter off −0.38 (już
   w profilu). Rozdzielczość map/kaskady/cache dalekich kaskad mogą dać najwyżej ułamek tego — nie warto.
5. **Post-process:** `r_PostProcessEffects` silnik blokuje (NOT applied), `r_DepthOfField` trzymany przez grę,
   motion blur już 0, flary/aberracja ~0 ms. SSDO off −0.67 ms (A/B) to jedyny duży post — opcja w panelu (#6).
6. **85 % + FSR1/CAS:** CAS = wyostrzanie → według naszych pomiarów zwiększa migotanie (sharpening 50 % podwajał
   piksele migoczące) — nie polecam. FSR1 EASU bez RCAS przy 85 % (−2.2 ms) to możliwa poprawa ostrości bez
   migotania — wymaga implementacji passu (1–2 sesje) i oceny w goglach.

## Dodatek E059 (2026-11-22 03:30): kandydat 90 fps — zmierzony razem

Szczegóły i dowody: `docs/ENGINE_NOTES.md` E059. Wszystko L2 (symulator, bez kosztu kompozytora SteamVR).
- Rozmiar oczu działa od pierwszej sceny (`EyeSizeAtStart=1`); zmiana rozdzielczości w trakcie sesji nie działa (silnik odbudowuje rozmiar startowy) — panel działa od następnego startu.
- Profil: 90 % (2408x2456 przy SteamVR 100 %), `r_SSDO 0`, `r_ShadowJittering 0`, `VrSharpening=0`, `ReadbackSmallMaxStale=60`, foveacja eye 26/42 (fixed 45/60 bez wzroku).
- Przejście 180 s przy 90 Hz: 900/900 klatek w każdym oknie 10 s po ~40 s od startu sceny, odstępy > 20 ms 0.3–0.5 %. Turbo w ruchu: GPU 8.1–8.5 ms średnio, 3.1–8.4 % klatek > 11.1 ms (dwa przebiegi) (95 %: 9.3 ms / 11.0 %, 100 %: 9.5 ms / 12.4 %).
- Odrzucone: view distance 35/20 (znikają dalekie domy/drzewa), `FoveationLensCull` (prawdziwa maska PSVR2: rogi są widoczne).
- Źródło spików: wymuszone czekania odczytu 32x32 (20–77 na 10 s) → limit 60 (90 Hz: 64 → 4 czekania, okna 796–883 → 900 klatek).

## Dodatek E063 (2026-11-22 14:50): migotanie w ruchu — wcześniejsza metryka go nie widziała

Szczegóły: `docs/ENGINE_NOTES.md` E063. Wszystko L2 (symulator), lewe oko, 2672x2728, `tools/sim-e63-script.txt`.
- **Nowa metryka `tools/flicker_motion.py`:** ruch całego obrazu między kolejnymi klatkami (korelacja fazowa +
  Lucas–Kanade, sub-piksel) jest odejmowany przesunięciem Fouriera; to, co zostaje (|dL| > 12 w ≥ 25 % par), to
  pełzanie krawędzi, aliasing, iskrzenie alpha-testu, wiatr. Statyczna metryka E057 (0.01–0.08 %) pokazywała już
  „prawie zero”, a przy powolnym obrocie głowy 2°/s migotało **12.7–13.1 %** pikseli (E057 s4-nodesk1, E062 e63-base1);
  wyostrzanie i jitter cieni usunęły tylko ~25 % migotania w ruchu (s1-base 16.9 %). W goglach głowa nigdy nie stoi,
  stąd zgłoszenie „migocze przy wyostrzaniu 0 i 100, także na monitorze” (monitor = kopia lewego oka).
- **Źródła (mapa `flicker-yaw-left.png`):** korony drzew (alpha-test), linie energetyczne (cienka geometria), krawędzie
  domu/okien, żywopłot; droga prawie wcale. Bez AA silnika (E038) nic tego nie wygładza w czasie.
- **Lek: własne TAA (`VrAntiAliasing=2`):** obrót 2°/s 13.1 → 0.31 %, obrót drążkiem 11.5 → 0.18 %, chód 8.1 → 3.6 %,
  drżenie głowy 0.51 → 0.04 % (e63-cand1 vs e63-base1). FXAA w TAA tylko zmiękcza (e63-taa2/taa4) → wyłączone.
- **Inne dźwignie zmierzone:** anizotropia 16 (bez TAA) ostrość +15 %, migotanie w ruchu lekko w górę; grupy spec-3
  (LOD: e_LodRatio 13 + e_ObjQuality 3 + e_ViewDistRatioDetail 60; cienie/detal: shadow 1024 + blur 3, detal 8 m,
  normal mapy terenu, pula 1024) w A/B w runie nie zmniejszają migotania (13.7→14.0 / 13.4→14.7 % bez TAA) i są
  w szumie kosztu (−0.9 / −0.04 ms).
