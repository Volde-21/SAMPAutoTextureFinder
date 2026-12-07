# SA-MP Auto Texture Finder 1.0.0

Plugin `.asi` untuk GTA San Andreas 1.0 US + SA-MP: panel ImGui (F5) untuk mencari tekstur
GTA SA dengan thumbnail asli, lalu menyalin `SetObjectMaterial(...)`, menyalin `/edittexture ...`,
atau langsung menerapkannya ke server.

- **TAHAP 1:** struktur proyek, hook D3D9 (EndScene + Reset), kontrol input/kursor, UI lengkap.
- **TAHAP 2:** auto-scanner `.dat`/`.ide`/`.img`/`.txd` + modloader + cache SA-MP 0.3.DL,
  dijalankan di `std::thread` latar belakang, hasil disimpan ke `samp_tex_cache.bin`.
- **TAHAP 3:** `TextureManager`: pembaca raster TXD langsung dari file, dekoder DXT1/3/5 + BGRA,
  atlas 2048×2048 dengan LRU, worker thread, upload maks 2 thumbnail per frame.
- **TAHAP 4:** integrasi final: thumbnail atlas di grid, Copy PAWN / Copy Command + toast,
  Apply untuk 0.3.DL R1, input Model ID manual untuk tekstur 0.3.DL, shutdown bersih,
  dan build otomatis lewat GitHub Actions.

## Struktur

```
SAMPAutoTextureFinder/
├─ .github/workflows/build.yml            build otomatis .asi (windows-latest, MSBuild, Release|Win32)
├─ SAMPAutoTextureFinder.sln / .vcxproj   Win32, C++17, /MT, output .asi
├─ setup_deps.ps1                         clone ImGui v1.91.8 + Kiero + MinHook, aktifkan D3D9/MinHook
├─ third_party/                           (dibuat oleh setup_deps.ps1, tidak di-commit)
└─ src/
   ├─ dllmain.cpp                         DllMain -> Plugin::Start / Stop
   ├─ core/
   │  ├─ Plugin.*                         bootstrap thread, init ImGui + TextureManager, EndScene/Reset, shutdown
   │  ├─ Log.*                            log thread-safe -> SAMPTextureFinder.log
   │  ├─ Memory.*                         baca/tulis memori aman (SEH) + Patch yang bisa di-restore
   │  ├─ Paths.*, StringUtil.h            folder game, util path & string
   │  ├─ GameVersion.* / GameAddresses.h  deteksi 1.0 US, alamat GTA SA
   ├─ hook/
   │  ├─ D3D9Hook.*                       Kiero + MinHook: Reset (#16), EndScene (#42)
   │  └─ DeviceResources.*                registry resource D3DPOOL_DEFAULT (lost/reset)
   ├─ input/InputManager.*                WndProc: F5/ESC, blok input, kunci kamera, lepas tombol
   ├─ samp/SampBridge.*                   deteksi versi samp.dll + CInput::Send (R1, R3-1, 0.3.DL-R1)
   ├─ scanner/
   │  ├─ FileReader.*                     baca file posisi (ReadAt), RAII, share-read dengan game
   │  └─ scanner.h / scanner.cpp          IMG VER2, parser TXD, IDE/DAT, modloader, 0.3.DL,
   │                                      cache biner, TextureScanner (std::thread + std::mutex)
   ├─ texture/
   │  └─ texture_manager.h / .cpp         raster reader, dekoder DXT/BGRA, atlas + LRU, worker
   ├─ data/
   │  ├─ TextureTypes.*                   TextureEntry, kategori otomatis, snippet PAWN/command
   │  └─ TextureDatabase.*                snapshot immutable thread-safe
   └─ ui/
      ├─ Theme.*                          style gelap + font Segoe UI
      ├─ ThumbnailProvider.h              antarmuka thumbnail (diimplementasikan TextureManager)
      └─ TextureBrowser.*                 panel: search, kategori, grid + thumbnail, ID manual, toast, Re-Scan
```

## Build tanpa Visual Studio (GitHub Actions)

Workflow `.github/workflows/build.yml` berjalan di runner `windows-latest` setiap ada push,
pull request, atau dijalankan manual (**Run workflow**):

1. Checkout repo.
2. `microsoft/setup-msbuild@v2` menyiapkan MSBuild + toolset MSVC yang sudah ada di runner.
3. `setup_deps.ps1` meng-clone Dear ImGui v1.91.8, Kiero, dan MinHook ke `third_party/`
   (dilewati kalau sudah ada), lalu menyalakan `KIERO_INCLUDE_D3D9` dan `KIERO_USE_MINHOOK`.
4. `msbuild SAMPAutoTextureFinder.vcxproj /p:Configuration=Release /p:Platform=Win32`.
5. Memastikan `bin/Release/SAMPAutoTextureFinder.asi` ada, lalu meng-upload `.asi` (+ `.pdb`)
   sebagai artifact **SAMPAutoTextureFinder-asi** (disimpan 30 hari).

**Unduh hasilnya:** tab **Actions** di repo → klik run terbaru "Build SAMPAutoTextureFinder.asi"
yang bertanda centang hijau → bagian **Artifacts** di bawah → `SAMPAutoTextureFinder-asi`
(file `.zip`, berisi `SAMPAutoTextureFinder.asi`). Untuk mengunduh artifact harus login ke GitHub.

Kalau run gagal (tanda silang merah), buka step **Build Release Win32**: pesan error compiler
ada di sana.

## Build lokal (opsional)

1. Visual Studio 2022 atau lebih baru (workload *Desktop development with C++*) dan Git.
2. Ambil dependensi:
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\setup_deps.ps1
   ```
3. Buka `SAMPAutoTextureFinder.sln`, pilih **Release | x86**, Build.
4. Hasil: `bin\Release\SAMPAutoTextureFinder.asi`.

## Instalasi

1. Pastikan ada ASI Loader di folder GTA SA (umumnya sudah ada lewat SA-MP/modloader/CLEO).
2. Salin `SAMPAutoTextureFinder.asi` ke folder GTA SA (sebelah `gta_sa.exe`).
3. Masuk game, tekan **F5** untuk membuka/menutup panel (ESC juga menutup).
4. Log: `SAMPTextureFinder.log` di folder GTA SA.

## Cara kerja scanner (TAHAP 2)

1. **Cari sumber** (`LocateGameSources`):
   - `data\default.dat` + `data\gta.dat` → baris `IDE` dan `IMG`.
   - `SAMP\*.ide` + `SAMP\*.img` → model objek SA-MP (18631 ke atas).
   - `modloader\**`: `.ide`/`.dat` menimpa file stock bernama sama, `.img` ditambahkan,
     `.txd` lepas menimpa TXD bernama sama. Folder/file berawalan `.` dilewati.
   - `Documents\GTA San Andreas User Files\SAMP\cache\**` (lewat `SHGetFolderPathA(CSIDL_PERSONAL)`),
     semua file tanpa melihat ekstensi.
2. **Fingerprint** = hash dari path + ukuran + waktu modifikasi semua sumber di atas.
3. **Cache valid?** `samp_tex_cache.bin` (folder GTA, fallback `%LOCALAPPDATA%\SAMPTextureFinder\`)
   dengan fingerprint sama → langsung dimuat. Waktu muat dicatat di log dan di status bar.
4. **Scan penuh** kalau cache tidak ada, rusak, atau sumber berubah:
   - IDE section `objs`/`tobj`/`anim` → Model ID ↔ TXD (ID sama: file terakhir menang).
   - Direktori IMG VER2 dibaca sekali. Untuk tiap TXD yang dipakai, hanya header chunk dan
     `rwID_STRUCT` milik setiap Texture Native (raster) yang dibaca; data piksel dilompati dengan seek.
     Urutan baca diurutkan per arsip/offset supaya cepat di HDD.
   - Cache 0.3.DL: file yang 4 byte pertamanya `0x00000016` (RW Texture Dictionary) di-parse.
     Kategorinya "0.3.DL Server", nama TXD = nama file, dan folder server disimpan sebagai `source`
     (muncul sebagai tooltip dan ikut bisa dicari).
   - Thread memakai `THREAD_MODE_BACKGROUND_BEGIN` (CPU + I/O prioritas rendah) supaya streaming GTA
     tidak tersendat.
5. **Simpan cache** ke `.tmp` lalu `MoveFileEx` (atomik), lalu publikasikan ke UI.

Tombol **Re-Scan Textures** menghapus cache lama lalu scan ulang di background. Data lama tetap
tampil sampai hasil baru siap.

## Cara kerja TextureManager (TAHAP 3)

1. **Acquire (thread render)**, dipanggil hanya untuk kartu yang terlihat (`ImGuiListClipper`):
   - Thumbnail sudah ada di atlas → slot ditandai "baru dilihat" (LRU), lalu UV `(u0,v0)-(u1,v1)` dikembalikan.
     UV diberi inset setengah texel supaya filtering tidak bocor ke slot tetangga.
   - Belum ada → kunci masuk daftar pending, dan permintaannya dicatat untuk frame ini.
2. **BeginFrame (thread render)**:
   - Permintaan frame sebelumnya didorong ke depan `std::deque`, dengan urutan kartu dipertahankan.
     Antrean dibatasi 256; permintaan lama di belakang dibuang dan akan diminta ulang kalau terlihat lagi.
   - Maksimal **2** hasil decode di-upload ke atlas per frame (`LockRect` sub-rect 128×128, RGBA → BGRA).
3. **Worker thread** (prioritas background):
   - Indeks TXD (IMG, modloader, cache 0.3.DL) dibangun sekali per generasi database.
   - Hanya Texture Native yang namanya cocok yang dibaca. Mip level terkecil yang masih ≥128 px dipilih,
     di-decode, lalu di-resize (box 2×2 + bilinear) ke 128×128.
   - Format yang didukung: DXT1/2/3/4/5, A8R8G8B8, X8R8G8B8, R5G6B5, A1R5G5B5/X1R5G5B5, A4R4G4B4, L8, A8L8, PAL8.
4. **Atlas:** maksimal 4 × 2048×2048 (1.024 slot), dibuat lazy hanya saat dibutuhkan. Kalau penuh,
   slot LRU ditimpa tanpa menghapus objek texture D3D9.
   - GPU dengan dynamic texture memakai `D3DPOOL_DEFAULT`: tidak ada salinan di RAM.
     `OnDeviceLost()` melepas atlas dan mengosongkan slot, lalu thumbnail di-decode ulang saat terlihat lagi.
   - GPU lain memakai `D3DPOOL_MANAGED`, yang otomatis selamat dari Reset.
5. **Re-Scan / database berubah:** mapping slot dikosongkan, texture D3D9 dipakai ulang, dan indeks TXD dibangun ulang.

## Integrasi final (TAHAP 4)

- **Grid:** setiap kartu yang terlihat memanggil `TextureManager::Acquire`. Kalau sudah siap,
  `ImGui::Image(atlas, 128×128, uv0, uv1)` digambar di atas pola papan catur (untuk tekstur transparan).
  Selama decode berjalan, kartu menampilkan kotak abu-abu "Loading..."; kalau TXD tidak bisa dibaca,
  tampil "No Preview".
- **Copy PAWN:** `SetObjectMaterial(CreateObject(...), 0, <ModelID>, "<TXD>", "<Texture>", 0xFFFFFFFF);`
- **Copy Command:** `/edittexture 0 <ModelID> <TXD> <Texture>`
- Keduanya masuk clipboard dan memunculkan toast **"Copied to clipboard!"** selama 2 detik
  di pojok kanan bawah panel.
- **Apply:** mengirim `/edittexture ...` lewat `CInput::Send` milik `samp.dll` (`__thiscall`, dibungkus SEH):

  | Versi SA-MP | Entry point samp.dll | Pointer CInput | Send |
  |---|---|---|---|
  | 0.3.7-R1 | `0x31DF13` | `+0x21A0E8` | `+0x65C60` |
  | 0.3.7-R3-1 | `0xCC4D0` | `+0x26E8CC` | `+0x69190` |
  | 0.3.DL-R1 | `0xFDB60` | `+0x2ACA14` | `+0x69340` |

  Kalau versi tidak dikenali atau pemanggilan gagal, command disalin ke clipboard dan toast beraksen
  merah (3,5 detik) menjelaskan alasannya, jadi game tidak crash.
- **Model ID manual (0.3.DL):** tekstur kategori "0.3.DL Server" tidak punya Model ID (-1).
  Di baris "ID:" kartunya ada kolom angka; isi Model ID objek server, lalu Copy PAWN, Copy Command,
  dan Apply memakai angka itu. Nilai disimpan per tekstur selama game berjalan (kosongkan ke -1
  untuk menghapus). Apply tetap nonaktif selama ID masih -1.
- **Shutdown:** `DLL_PROCESS_DETACH` saat game keluar hanya memberi sinyal stop ke thread scanner dan
  worker TextureManager (thread di-detach, tidak di-join di bawah loader lock), jadi tidak ada deadlock.
  Saat DLL di-unload manual: hook D3D9 dilepas, WndProc dikembalikan, browser dihapus,
  TextureManager melepas atlas, lalu ImGui dihancurkan, berurutan.

## Checklist uji

- [ ] Run GitHub Actions hijau dan artifact berisi `SAMPAutoTextureFinder.asi`.
- [ ] Log berisi "Hook D3D9 terpasang", "ImGui siap", "Sumber: ... DAT, ... IDE, ... IMG ...".
- [ ] Login pertama: status bar menampilkan progres SCANNING lalu "N tekstur (scan X dtk)".
- [ ] `samp_tex_cache.bin` muncul. Login berikutnya: "N tekstur (dari cache, X ms)".
- [ ] Grid menampilkan thumbnail asli; scroll cepat tidak membuat FPS turun drastis.
- [ ] Cari `10765`, `airportgnd`, atau `white` → Copy PAWN/Command berisi model/TXD/tekstur yang benar,
      toast "Copied to clipboard!" muncul 2 detik.
- [ ] Apply di server 0.3.7 / 0.3.DL → command terkirim (cek chat/server).
- [ ] Tekstur "0.3.DL Server": isi Model ID manual → Copy/Apply memakai ID tersebut.
- [ ] Alt-Tab / ganti resolusi saat panel terbuka → thumbnail muncul lagi, tidak crash.
- [ ] Keluar game (/q) → proses tertutup normal, tidak hang.

## Batasan yang diketahui

- **Kode belum pernah dikompilasi di lingkungan pembuatnya** (tidak ada compiler MSVC). Run
  GitHub Actions pertama adalah kompilasi pertama. Kalau ada error, kirim log step
  "Build Release Win32" untuk diperbaiki.
- Entry point `0xFDB60` untuk deteksi 0.3.DL-R1 belum terverifikasi. Kalau samp.dll 0.3.DL kamu punya
  entry point lain, log mencatat nilainya dan Apply jatuh ke mode salin-ke-clipboard.
- Model ID 0.3.DL tidak dibaca otomatis (offset `CArtInfo` belum terverifikasi), jadi harus diisi manual.
  Kolomnya ada langsung di kartu tekstur, karena panel ini tidak punya panel detail terpisah.
- Nama TXD 0.3.DL = nama file cache (sering berupa hash), bukan nama TXD di `artconfig.txt` server.
- F5 selalu ditelan plugin, jadi fungsi F5 bawaan SA-MP (statistik jaringan) tidak muncul.
- Kalau ada mod lain yang mensubclass WndProc **setelah** plugin ini, mod itu menerima input lebih dulu.
