# DLSS / upscalery dla RaptureVR — studium (Faza 4)

Data: 2026-11-21. Poziom dowodu: **L1 (offline)**. Nic tu nie było uruchomione w grze ani w goglach.
Źródła: `docs/ENGINE_NOTES.md` E015, E027, E035, E038, E043, E051–E055; `docs/ROUTE_TO_90FPS.md`;
odczyt stringów z `Rapture_Release.exe` (tylko odczyt); mod referencyjny KCD1VR (`references/KCD1VR`,
`src/DlssUpscaler.cpp`, README); notatki z własnego modu użytkownika Darkness2VR
(`C:/Users/Trilex/Darkness2VR/.agent-skills-darkness-20261105/docs/agent-workflow/handoffs/HANDOFF-dlss45-*`);
`nvidia-smi`.

## Rekomendacja (krótko)

**Na teraz: nie wpinać DLSS.** Nie da się go podłączyć tanio, bo silnik w stereo nie oddaje wektorów ruchu
(każdy tryb AA ≠ 0 daje czarne oczy, E038), obraz, który mod przechwytuje, ma już wpalone UI (napisy),
a zysk FPS po odjęciu kosztu DLSS to w najlepszym razie ~1,5–3,5 ms. DLAA (bez skalowania) przy naszym
budżecie **obniżyłoby** FPS o ~2–4 ms.

Kolejność, która daje więcej za mniej:

1. **Najpierw 90 fps** (migotanie poniżej 90 to w dużej części judder reprojekcji, E051): Auto resolution
   + foveation już są; to robi teraz sesja „kandydat 90”.
2. **Badanie L3: dlaczego `r_AntialiasingMode` ≠ 0 czerni oczy w stereo** (E038, przyczyna niezbadana).
   Jeśli SMAA 1X zadziała → zastępuje FXAA (lepsze krawędzie, ~ten sam koszt). Jeśli SMAA 1TX/2TX
   zadziała → **natywne temporalne AA silnika** z jego własnymi wektorami ruchu i UI rysowanym po AA —
   to najtańsza realna poprawa migotania. To jest też warunek wstępny metody KCD1VR na DLSS.
3. **Dopiero potem, i tylko jeśli FPS nadal brakuje**: eksperyment DLSS SR (preset K lub CNN) za flagą,
   metodą KCD1VR, z pomiarem A/B w ms.
4. Opcjonalnie, tanio: **FSR 1 (EASU+RCAS)** jako lepsze skalowanie, gdy Auto resolution zejdzie poniżej
   100 % — ostrość, nie flicker.

## 1. Czy DLSS da się wpiąć — wymagania vs. co daje silnik

DLSS SR/DLAA (NGX) na każde oko potrzebuje: koloru w rozdzielczości renderu (najlepiej przed tonemapem
i **przed UI**), głębi, wektorów ruchu w pikselach renderu, sub-pikselowego jittera projekcji (i jego
wartości), opcjonalnie ekspozycji (lub auto-exposure), resetu historii przy cięciach kamery. Każde oko
= osobny feature NGX z własną historią.

| Wejście | Co mamy w Rapture | Ocena |
|---|---|---|
| Kolor | Mod bierze oczy **po** finalnym kompozytorze (`XrFollowCompositor`, E038); interfejs Scaleform rysuje **prosto w tekstury oczu** (E036). Czyli: post-tonemap, z napisami i UI. | Trzeba przechwycić kolor przed pierwszym rysowaniem Scaleform (punkt istnieje — `prompt_draw` widzi te draw-calle) i UI oddać osobno w pełnej rozdzielczości (KCD1VR robi UI jako przezroczysty quad). Inaczej napisy PL rozmazane i w niższej rozdzielczości. Duża praca. |
| Głębia | Silnik ma liniową głębię (`$ZTarget`, rekonstrukcja z E027). Per oko jest osobny przebieg sceny (E014). | Do wyciągnięcia hookiem (jak w KCD1VR: `depthSlot`), wymaga sondy L3 (który slot/tekstura w tym exe). |
| Wektory ruchu | Exe ma tę samą generację CryEngine co KCD: `r_MotionBlur` (1 = kamera, 2 = kamera + obiekty), `$VelocityObjects`, `r_MotionBlurGBufferVelocity`, `TXAAUnpackVelocitytoFp16`, SMAA 1X/1TX/2TX, `r_AntialiasingTAAPattern` (wzorce jittera, Halton), `r_AntialiasingModeEditor`. | Silnik je **produkuje**, ale ścieżka, która je konsumuje (temporalne AA), w stereo daje czarne oczy (E038). KCD1VR bierze ruch z shadera SMAA 1TX/2TX (wymaga włączonego 1TX w menu). U nas tego nie da się dziś użyć. **Ruch kamery można liczyć samemu**: mod sam buduje kamery oczu (E023/E055), zna więc dokładnie bieżącą i poprzednią macierz każdego oka → wektor = reprojekcja z głębi (to samo robi shader „dense motion” KCD). Ruch obiektów (`$VelocityObjects`) tylko przy `r_MotionBlur 2` — koszt i niepewne zachowanie w stereo. Wiatr w roślinności raczej nie trafia do bufora prędkości → ryzyko smużenia na trawie/drzewach (Rapture to głównie roślinność). |
| Jitter | Mod buduje `CCamera` oka; KCD1VR dodaje jitter jako przesunięcie frustum (`Hooks.cpp:477–486`). | Wykonalne. Skutki uboczne do sprawdzenia: cienie/SSAO z własnym jitterem (`r_ShadowJittering`, `VOJitter_Temporal`), readback okluzji (E054), mapa VRS foveation (E035), naprawa decali (E015/D013). |
| Ekspozycja | Wejście post-tonemap LDR → ekspozycja 1.0 / auto. | OK dla LDR, gorsza jakość niż HDR. |
| Per oko przy cantingu (E055) | Oczy obrócone o ±9°, **frustum symetryczny** 2672x2728. | Dla DLSS bez znaczenia: każde oko to zwykła kamera z symetrycznym frustum i własną historią. Wektory ruchu liczone z macierzy danego oka (z obrotem cantingu). Canting nie jest przeszkodą. |
| Rozdzielczość renderu niższa niż wyjście | Rozmiar oczu = rozmiar renderu silnika (resize, E040/E051). Silnik robi post i UI w tej samej rozdzielczości. | Przy DLSS skalującym trzeba rozdzielić: scena w np. 67 % → DLSS → 100 %, a UI osobno w 100 %. To jest sedno pracy (patrz kolor). |

**Wniosek 1:** technicznie możliwe (KCD1VR dowodzi, że w tej generacji CryEngine DX11 w dual rendering
działa), ale u nas brakuje dwóch rzeczy, które KCD miał za darmo: działającego trybu SMAA 1TX w stereo
(źródło ruchu i punkt hooka przed UI) oraz koloru bez UI. Trzeba je zbudować samemu.

## 2. Czy pomoże na migotanie i FPS — liczby

GPU użytkownika: **NVIDIA GeForce RTX 5070, 12 GB, sterownik 621.14** (`nvidia-smi`).

**Koszt DLSS zmierzony na tej samej karcie** (Darkness2VR, test syntetyczny D3D12, wyjście 2676x2728 na
oko — praktycznie nasze 2672x2728; to pomiar z innego projektu, dla nas L1):

| Tryb (wyjście 2676x2728) | ms / oko | ms / para |
|---|---|---|
| Preset K (transformer), Quality 1784x1818 | 1,89 | 3,78 |
| Preset K, DLAA 100 % | 1,95 | 3,90 |
| Preset F (CNN), Quality | 0,80 | 1,60 |
| Preset M (4.5), Quality | 3,78 | 7,56 |
| FSR 3.1.5 (temporalny), Quality | 0,98 | 1,96 |
| własny pass wektorów ruchu + obiekty (tam) | 0,07–0,46 | 0,14–0,92 |

W prawdziwej grze (Darkness2VR, DLAA 2676x2728) zmierzono **2,95–3,67 ms na oko** i użytkownik zgłosił
bardzo rozmyty obraz. KCD1VR (README): DLSS „nie dał dużego zysku netto” i natywny render może wyglądać
lepiej przy podobnym koszcie.

**Nasz budżet:** 2672x2728 = 7,29 MP/oko, tyle samo co 3600x2024 z play1 (E043): 73–87 fps,
render-bound → ~11,5–13,7 ms na klatkę przy budżecie 11,1 ms. Brakuje ~0,4–2,6 ms.

**Szacunek DLSS Quality (67 % liniowo = 1781x1819 = 44 % pikseli)**, inferencja:
- oszczędność renderu: jeśli 60–80 % czasu GPU skaluje się z pikselami (nie zmierzone, ROUTE_TO_90FPS
  daje próg f≈0,5), to 0,56 × (7–10 ms) ≈ **4–5,5 ms mniej**;
- koszt: DLSS K 3,8 ms (para) + ruch ~0,3 ms + osobny UI ~0,2 ms ≈ **4,3 ms** → zysk netto **~0–1 ms**;
  z presetem CNN (F) 1,6 + 0,5 ≈ 2,1 ms → zysk netto **~2–3,5 ms**;
- **DLAA (100 %)**: brak oszczędności, koszt +2–4 ms → **spadek** z ~80 do ~65–70 fps. Wyklucza się
  przy obecnym budżecie.

Dla porównania (już zrobione, za darmo): Auto resolution do 85 % daje ~28 % mniej pikseli bez kosztu
upscalera (E051); foveation VRS 0,7–1,5 ms (E035).

**Migotanie:** dwa źródła. (a) FPS < 90 → reprojekcja SteamVR / judder — DLSS pomaga tylko pośrednio
(przez FPS). (b) Aliasing krawędzi i sub-pikselowe migotanie roślinności przy płynnych 90 — tu
temporalne AA (DLSS/DLAA, SMAA 1TX/2TX, TAA) realnie pomaga dużo bardziej niż FXAA (E052: FXAA tylko
zmiękcza krawędzie w obrębie klatki). Ale jakość DLSS zależy od wektorów ruchu: bez ruchu obiektów
i wiatru w roślinności → smużenie/ghosting na trawie, w VR bardzo widoczne. Przy pełnych wektorach
silnika (gdyby 1TX działał w stereo) DLSS byłby wyraźnie lepszy od FXAA.

## 3. Alternatywy tańsze we wdrożeniu

| Opcja | Wejścia | Na flicker | Na FPS | Koszt GPU (szac.) | Nakład | Uwagi |
|---|---|---|---|---|---|---|
| **Naprawa SMAA 1X/1TX/2TX silnika w stereo** | silnik sam | 1X: lepsze krawędzie niż FXAA; 1TX/2TX: **duża poprawa** (temporalne, z wektorami silnika) | 0 | ~0,3–0,6 ms/oko (szac.) | 2–5 sesji, niepewne (przyczyna E038 nieznana; podobnie jak E015 może to być stan per klatka zużywany przez pierwsze oko — hipoteza) | UI rysowane po AA → napisy ostre. Otwiera też drogę KCD do DLSS. **Rekomendowany pierwszy krok.** |
| **FSR 1 (EASU + RCAS)**, MIT | tylko kolor | brak; RCAS może **wzmocnić** shimmer | pozwala renderować 77–85 % z ostrzejszym wynikiem niż skalowanie kompozytora SteamVR | ~0,3–0,5 ms/oko | 1–2 sesje (pass obok `eye_aa`, po FXAA) | Sens tylko gdy Auto resolution < 100 %. UI też przeskalowane (jak dziś). |
| **NIS** (NVIDIA Image Scaling SDK, MIT) | tylko kolor | brak | jak FSR 1 | ~0,2–0,4 ms/oko (Darkness2VR: para ~0,13 ms przy foveated) | 1–2 sesje | Praktycznie równoważne FSR 1; wybrać jedno. |
| **CAS** | kolor | gorzej (wyostrzanie = więcej migotania) | 0 | ~0,1 ms | <1 sesja | Silnik ma już `r_Sharpening` (E043), panel go steruje. Nic nowego nie wnosi. |
| **Własne TAA w modzie** | kolor, głębia per oko, macierze (mamy), jitter (mamy przez kamerę) | duża poprawa, ryzyko ghostingu | 0 (lub z upscalingiem jak TAAU) | ~0,5–0,8 ms/oko | 5–8 sesji | Ten sam problem z UI co DLSS (kolor z napisami) → wymaga przechwycenia przed Scaleform. Działa na każdym GPU, brak SDK. Bez jittera = tylko stabilizacja temporalna (słabsza). |
| **DLSS SR (K / CNN)** | jak w p. 1 | duża (jeśli wektory dobre) | netto ~0–3,5 ms (szac.) | 1,6–3,8 ms para | 10–14 sesji | Tylko RTX. Patrz ryzyka. |
| **FSR 3.1 temporalny** | jak DLSS | jak DLSS, trochę słabszy | podobnie, tańszy (~2 ms para) | ~2 ms para | jak DLSS | Wszystkie GPU; licencja MIT. Gdyby iść w upscaler temporalny, to ta sama infrastruktura obsłuży oba. |

## 4. Licencja, redystrybucja, nakład, ryzyka

**Licencja.** DLSS SDK (github.com/NVIDIA/DLSS, „NVIDIA DLSS SDK License”) pozwala dołączyć
`nvngx_dlss.dll` do aplikacji; KCD1VR (MIT) robi dokładnie to: pobiera SDK przy budowie, linkuje
`nvsdk_ngx_d.lib`, wysyła `nvngx_dlss.dll` + `NVIDIA-DLSS-LICENSE.txt` i inicjuje
`NVSDK_NGX_D3D11_Init_with_ProjectID` z własnym GUID projektu (`ENGINE_TYPE_CUSTOM`). Bezpośrednie NGX
jest prostsze niż Streamline (Streamline wymaga podpisanych pluginów/interposera i ma osobną licencję).
**Do potwierdzenia przed wydaniem:** aktualny tekst licencji (wymagania atrybucji / znaku towarowego
„NVIDIA DLSS”) i czy TrilexModInstaller może pakować DLL w katalogu (allowlista, E046). Nie czytałem
dziś pełnego tekstu licencji — to jest luka tego studium. FSR 1/FSR 3/NIS/CAS: MIT, bez problemu.

**Nakład DLSS SR (szacunek, sesje agenta):**
1. sonda L3 trybów AA w stereo (E038) i punktu „przed UI” — 1–2;
2. przechwycenie koloru przed Scaleform + UI jako osobna warstwa w 100 % — 2–3;
3. głębia per oko + wektory ruchu z własnych macierzy (opcjonalnie `$VelocityObjects`) — 2;
4. jitter w `vr_camera` + skutki uboczne (cienie, okluzja, VRS, decale) — 1–2;
5. NGX: dwa feature'y, reset historii przy cięciach/ekranie kinowym (E041), zmianie rozmiaru (E053) — 1;
6. strojenie ghostingu roślinności + L4 w goglach — 2–3.
Razem **~10–14 sesji**, ryzyko wysokie.

**Ryzyka:**
- napisy/UI: bez rozdzielenia UI DLSS rozmyje polskie napisy (cel projektu);
- smużenie roślinności bez ruchu wiatru; w VR źle znoszone;
- jitter może rozbić rzeczy dziś naprawione (decale E015, cienie E027, okluzja E054);
- dodatkowe ~2–4 ms GPU na karcie, która już miała dwa TDR (E043, E047, przyczyna nieznana);
- Darkness2VR: zmierzony realny koszt w grze był wyższy niż w teście (2,95–3,67 vs ~1,95 ms/oko)
  i obraz „bardzo rozmyty”; KCD1VR: brak dużego zysku netto;
- tylko RTX — część użytkowników instalatora bez korzyści.

## Szacunek dla rekomendowanej ścieżki

| Krok | ms | Nakład | Na flicker |
|---|---|---|---|
| 90 fps (Auto res + foveation, w toku) | – | w toku | usuwa judder |
| Sonda + naprawa SMAA w stereo | +0,3–0,6/oko (szac.) | 2–5 sesji | 1X: trochę; 1TX/2TX: dużo |
| FSR 1 przy Auto < 100 % | +0,3–0,5/oko | 1–2 sesje | brak (ostrość) |
| DLSS SR (później, za flagą) | netto −0…−3,5 (szac.) | 10–14 sesji | dużo, jeśli wektory dobre |

Wszystkie liczby w tym pliku, poza tabelą kosztów DLSS z Darkness2VR i pomiarami E035/E043, są
inferencją. Pierwsza rzecz do zmierzenia (L3): udział czasu GPU skalujący się z pikselami przy
2672x2728 (A/B Auto 100 % vs 70 % w tym samym widoku) — od tego zależy cały zysk z upscalingu.
