# Studium: głębia oczu do kompozytora (`XR_KHR_composition_layer_depth`)

2026-11-22, Faza 4 (jakość obrazu / komfort), w obrębie otwartej bramki stereo E058.
Poziom dowodu całego studium: **L1 (offline)** — pliki i logi zainstalowanego SteamVR, dokumentacja,
kod modu i KCD1VR. Bez buildu, bez gry, bez gogli (drzewo robocze niepuste: E062/E063 w toku).

## Rekomendacja (krótko)

| Tryb | Rekomendacja | Dlaczego | Koszt (szac., L1) |
|---|---|---|---|
| **Performance (90 fps)** | **Nie** | Przy 90 fps reprojekcja prawie nie występuje; SteamVR na PSVR2 domyślnie i tak nie używa głębi aplikacji. | ~0,3–0,5 ms GPU/klatkę + praca CPU/sterownika (kopia 2×2672x2728) z budżetu ≤ ~9 ms L2 |
| **Quality (45 fps, klatka x2)** | **Nie teraz** (ewentualnie tani eksperyment L4, patrz §5) | Głębia działa w SteamVR tylko po włączeniu dwóch ukrytych, globalnych ustawień (UI tylko dla Steam Frame), a koryguje wyłącznie ruch **głowy** — chodzenie gałką (ruch kamery w grze) dalej będzie 45 Hz. | jw., ~0,3–0,5 ms przy budżecie ~22 ms — koszt nie jest problemem, zysk jest niepewny |
| **„Prawdziwe 45 fps → Motion Smoothing”** | **Nie** | Użytkownik ma Motion Smoothing globalnie **wyłączone**; bez zmiany jego ustawień SteamVR zrobi tylko zwykłą reprojekcję obrotu (to samo, co dziś robi powtórzenie klatki, ale z gorszym, nieprzewidywalnym pacingiem). | 0 |

Rozszerzenie **jest dostępne**, ale nie jest „używane” w domyślnej konfiguracji tego runtime'u z PSVR2 →
krok 4 zadania (implementacja jako opcja INI) **nie został wykonany** świadomie. Studium kończy się rekomendacją
„nie / nie teraz”, z opisem, jak to zrobić, gdyby test w goglach (§5) pokazał zysk.

## 1. Czy to coś da na tym runtime

### 1.1 Czy SteamVR ogłasza rozszerzenie — TAK (L1)

- Aktywny runtime: `HKLM\SOFTWARE\Khronos\OpenXR\1\ActiveRuntime` = `…\SteamVR\steamxr_win64.json`
  → `bin\vrclient_x64.dll`. SteamVR **2.18.4** (`steamvr.vrsettings: lastVersionNotice`).
- Tablica nazw rozszerzeń w `vrclient_x64.dll` (to, co runtime zwraca z `xrEnumerateInstanceExtensionProperties`)
  zawiera m.in.: **`XR_KHR_composition_layer_depth`**, **`XR_EXT_frame_synthesis`**, **`XR_FB_space_warp`**,
  `XR_KHR_visibility_mask`, `XR_FB_display_refresh_rate`, `XR_EXT_eye_gaze_interaction`, `XR_META_foveation_eye_tracked`,
  `XR_META_recommended_layer_resolution`, `XR_EXT_frame_composition_report`.
- Log modu **nie** wypisuje listy rozszerzeń (`src/xr_screen.cpp:204–212` sprawdza tylko 4 nazwy). SteamVR loguje,
  o co mod prosi (`Steam\logs\xrclient_Rapture_Release.txt`, 04:23:56): `XR_KHR_D3D11_enable, XR_FB_display_refresh_rate,
  XR_EXT_eye_gaze_interaction` — głębi mod dziś nie żąda. Klucz aplikacji: `steam.app.417880`.
- Ograniczenie: dowód ze stringów binarki, nie z wywołania API. Potwierdzenie L3 = jedna linia logu z pełną listą
  przy następnym buildzie (tania zmiana, proponowana w §6).

### 1.2 Czy kompozytor używa głębi — tylko po ręcznym włączeniu, zaprojektowane pod Steam Frame (L1)

Dowody z zainstalowanego SteamVR 2.18.4:

1. `vrcompositor.exe` zawiera ścieżki głębi: `depthReprojection`, `depthReprojectionMesh`,
   `depthReprojectionMeshGridResolution`, `depthReprojectionMeshScale`, `depthReprojectionMeshIgnoreMotionVectors`,
   `depthReprojectionOverride`, `appMotionVectors`, `TextureLayerDepth*`, `CGraphicsDevice::UpdateReprojectionDepth`,
   `S_DEPTH_REPROJECT: %d`, shadery `distort_vs_reproject_*_dp`, `frame_hallucination_*depth*`, licznik `framesWithDepth`.
   Kompozytor **umie** reprojekcję z głębią (siatka głębi, nie per-piksel) — ale to nie mówi, kiedy jest włączona.
2. Dashboard SteamVR (`resources/webinterface/dashboard/chunk~8012d0c89.js`) pokazuje sekcję „**Game Reprojection**”
   z przełącznikami `/settings/steamvr/depthReprojectionMesh` („Use application provided depth for reprojection when
   available”) i `/settings/steamvr/appMotionVectors` („…motion vectors for motion smoothing…”) **tylko gdy
   `VRHTML.IsSteamFrame()`**. Na PSVR2 tych opcji w UI nie ma.
3. `default.vrsettings` nie zawiera tych kluczy, `Steam\config\steamvr.vrsettings` użytkownika też nie
   (brak `depth*`, brak wpisu dla 417880) → obowiązuje wartość wkompilowana; wg (4) domyślnie **wyłączone**.
4. Niezależny projekt (frame-stream, Steam Frame): SteamVR ignorował wysyłaną głębię, dopóki nie ustawiono **obu**
   `depthReprojection` i `depthReprojectionMesh`; samo pierwsze rozdziera obraz szwem. Ustawienia są globalne.
   Głębia trafia do gogli jako siatka 64x64 na oko. (Jeden autor, tylko Steam Frame — traktować jako wskazówkę.)
5. Valve (Steamworks, „Performance Assessment Overlay”, dokumentacja Steam Frame): „strongly recommend submitting both
   motion vector and depth”; mapowanie: głębia → `XR_KHR_composition_layer_depth`, głębia + ruch →
   `XR_EXT_frame_synthesis` (vendor-agnostic) lub `XR_FB_space_warp`. Cel: „improved reprojection techniques”
   przy wyższych odświeżaniach. Strona nie mówi, że dotyczy innych gogli niż Steam Frame.
6. Motion Smoothing: kompozytor ma `TextureHallucinatedFrameDepth` (głębia w syntezie klatek), ale czy to głębia
   aplikacji, czy własna estymacja — nieustalone. Nieistotne tu: u użytkownika `steamvr.motionSmoothing: false`.

**Wniosek 1:** na PSVR2 z domyślnymi ustawieniami SteamVR głębia z warstwy zostałaby najpewniej **zignorowana**
(nie ma ścieżki w UI, klucze nie są ustawione). Czy kompozytor PC przy przewodowym PSVR2 w ogóle wykona reprojekcję
z głębią po ręcznym ustawieniu kluczy — **nieznane** (projekt Steam Frame robi warp po stronie gogli). Nakładki/kolizje
(dashboard, chaperone) — brak jakichkolwiek dowodów, że SteamVR używa głębi aplikacji do przesłaniania.

Test L3 z goglami podłączonymi, nienoszonymi nic tu nie rozstrzygnie: sesja nie dostaje fokusu (E056: oczy
2560x1440, brak SteamVR fps), a ocena reprojekcji wymaga ruchu głowy w goglach (L4).

## 2. Jak to zrobić w modzie (gdyby §5 pokazał zysk)

**Źródło głębi oka z tej samej klatki.** Silnik ma liniową głębię `$ZTarget` (R32F, odległość / far; DLSS_STUDY,
E027) i sprzętowy bufor D24S8. Każde oko to osobny przebieg sceny (E014), w praktyce na **tych samych** celach
renderu — głębię lewego oka trzeba skopiować, zanim prawe ją nadpisze. Potrzebny punkt zaczepienia „koniec sceny
oka N” (jak `depthSlot = 16` w KCD1VR `src/DlssUpscaler.cpp:39`, tam z shadera post-AA). `gfx_probe` już śledzi
cele/DSV (`TrackTargets`, `src/gfx_probe.cpp:912`), ale nie identyfikuje `$ZTarget` per oko → **nowa sonda L3**.
Readback okluzji 256x128 R32F (E021/E054) jest za mały i w trybie 2 stały — nie nadaje się.

**Konwersja i swapchain.** Swapchain głębi na oko `DXGI_FORMAT_D32_FLOAT` (lub D24_UNORM_S8_UINT), rozmiar = rozmiar
oka. Pełnoekranowy pixel shader czyta liniowe `$ZTarget` i pisze `SV_Depth` — wzór KCD1VR `ToDeviceDepth`
(`DlssUpscaler.cpp:623`): `viewZ = lin*far`, standard `(f - n*f/z)/(f-n)`; można od razu pisać reversed-Z i podać to
w `minDepth/maxDepth`. Niebo (lin = 1) → far.

**`XrCompositionLayerDepthInfoKHR`** w łańcuchu `next` każdego `XrCompositionLayerProjectionView`:
`subImage` = swapchain głębi oka (ten sam rect co kolor), `minDepth=0`, `maxDepth=1`, `nearZ`/`farZ` = dokładnie
wartości, które mod podaje do `CCamera::SetFrustum` dla oka (`src/vr_camera.cpp:202`) — w metrach (skala świata gry =
metry, E023). Przy reversed-Z: `nearZ` > `farZ` zgodnie ze specyfikacją (zamiana). Ekran kinowy / menu: bez głębi.
Quality: powtórzenie klatki (`xr_screen.cpp:601–613`) wysyła te same warstwy, więc ta sama głębia — poprawnie, bo
poza kolorem nic się nie zmienia.

**Koszt (szacunek L1, nie pomiar).** 2 × 2672x2728 = 14,6 Mpx; odczyt R32F + zapis D32 ≈ 117 MB/klatkę →
~0,2 ms teoretycznie na RTX 5070, realnie **0,3–0,5 ms** z przełączeniami stanu; do tego nieznany koszt po stronie
kompozytora (siatka 64x64 — mały) i 2 dodatkowe swapchainy (~58 MB VRAM). Performance: E061 ma 7,7–7,9 ms GPU średnio
i 2,6 % klatek > 11,1 ms — dodatkowe 0,4 ms podniesie odsetek spóźnionych klatek, a zysku brak. Quality (~11 ms przy
110 %, budżet 22 ms): koszt bez znaczenia.

## 3. Quality (45 fps, klatka wysłana dwa razy) — co by dała głębia

- Dziś: druga wysyłka niesie pozę z chwili renderu; SteamVR reprojektuje **obrót** do pozy z nowego okresu.
  Ruch głowy na boki/przód (translacja) w drugim okresie nie jest skorygowany → lekkie „pływanie” bliskich obiektów.
- Z głębią (jeśli kompozytor jej użyje): korekta paralaksy przy **translacji głowy** w drugim okresie. Rapture gra się
  zwykle na siedząco/stojąco z małą translacją głowy → zysk mały.
- **Chodzenie gałką = ruch kamery w grze**, którego kompozytor nie widzi (poza głowy się nie zmienia). Głębia tego
  nie naprawi — obraz przy chodzeniu dalej zmienia się co 22 ms. Na to pomaga dopiero synteza z wektorami ruchu
  (`XR_EXT_frame_synthesis` / `appMotionVectors`), co wymaga wektorów (ruch kamery da się policzyć z macierzy oczu,
  ruch obiektów/roślinności nie — DLSS_STUDY §1) i również jest w UI tylko dla Steam Frame.

**„Prawdziwe 45 fps → Motion Smoothing”** (mod przestaje powtarzać klatkę): u tego użytkownika
`motionSmoothing: false` globalnie, brak nadpisania dla 417880 → SteamVR nie syntetyzuje klatek, tylko pokazuje
starą z reprojekcją obrotu (jak dziś), ale bez gwarancji równego rytmu 2/2/2 (ryzyko 1/3 okresów = judder, E060 mierzy
98,6 % odstępów ~22 ms właśnie dzięki powtórce). Gdyby użytkownik sam włączył Motion Smoothing: synteza z optycznego
przepływu na roślinności Rapture = typowe „falowanie” krawędzi; oceniałby to tylko on, w goglach. Bez zmiany jego
ustawień — wariant nic nie daje.

## 4. Czego nie sprawdzono

- Wywołanie `xrEnumerateInstanceExtensionProperties` na żywo (tylko stringi binarki).
- Zachowanie `depthReprojection*` na przewodowym PSVR2 (kod gałęzi kompozytora nieczytany; to nie jest dokumentowane).
- Gdzie dokładnie silnik trzyma `$ZTarget` każdego oka (sonda L3).
- Koszt kopii — tylko szacunek, brak L2.

## 5. Jedyny sensowny eksperyment (L4, decyzja użytkownika)

Tylko jeśli Quality w goglach okaże się dobre, ale przeszkadza „pływanie” przy ruchu głowy:
1. Implementacja minimalna (opcja INI `XrDepthLayer=0` domyślnie): sonda `$ZTarget` per oko, kopia → D32, `DepthInfoKHR`.
2. Użytkownik **sam** (to globalne ustawienie SteamVR, wpływa na inne gry) dopisuje w `steamvr.vrsettings`, sekcja
   `steamvr`: `"depthReprojection": true, "depthReprojectionMesh": true`; po teście usuwa.
3. Porównanie w goglach Quality z/bez `XrDepthLayer`, ruch głowy na boki przy bliskim płocie/framudze.
Bez punktu 2 punkt 1 to kod, który nic nie zmienia na ekranie.

## 6. Tanie rzeczy na później (bez osobnej sesji)

- Logować pełną listę rozszerzeń runtime'u przy starcie (jedna linia) → potwierdzenie L3 §1.1 w każdym logu.

## Źródła

- Zainstalowany SteamVR 2.18.4: `bin\vrclient_x64.dll`, `bin\win64\vrcompositor.exe`, `resources\settings\default.vrsettings`,
  `resources\webinterface\dashboard\chunk~8012d0c89.js`, `…\localization\vrmonitor_english.json`;
  `Steam\config\steamvr.vrsettings`; `Steam\logs\xrclient_Rapture_Release.txt`.
- Valve, Steamworks: https://partner.steamgames.com/doc/steamhardware/steamframe/compat/perf_criteria
- frame-stream (Steam Frame, ustawienia `depthReprojection*`): https://github.com/arealjim/frame-stream
- Khronos: https://registry.khronos.org/OpenXR/specs/1.1/man/html/XrCompositionLayerDepthInfoKHR.html
- KCD1VR `src/DlssUpscaler.cpp` (konwersja liniowej głębi CryEngine na głębię urządzenia; tylko metoda).
