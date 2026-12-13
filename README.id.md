# MaxxECU MTune di Mac (Wine)

Jalankan **MaxxECU MTune**, software tuning untuk ECU MaxxECU, di Mac Apple Silicon atau Intel dengan Wine, tanpa VM Windows. Sebuah bridge USB kecil membuat MTune bisa menjangkau chip USB ECU dari macOS.

🇬🇧 **[Read in English →](README.md)**

![MaxxECU MTune 1.162.1 berjalan di MacBook (Apple M1, macOS 26) lewat Wine, menampilkan tabel bahan bakar (VE) dari base map BMW S54](docs/mtune-fuel-table.jpg)
*MTune 1.162.1 di MacBook Apple M1 (macOS 26), dibuka dari app MaxxECU MTune: tabel bahan bakar (VE) dari salah satu base map bawaan MTune (BMW S54 NA). Offline: tidak tersambung ke ECU.*

| | Status |
|---|---|
| MTune 1.162 berjalan (Apple M1, macOS 26) | ✅ Terbuka, semua menu dan halaman jalan, map offline bisa diedit |
| Installer di Mac bersih, Apple Silicon dan Intel | ✅ Diuji CI di setiap perubahan (macOS 26), termasuk mengunduh dan menjalankan MTune |
| Bridge USB: MTune menemukan dan membuka ECU, berkomunikasi lewat bridge | ✅ Diuji dengan ECU tiruan |
| Tersambung ke MaxxECU sungguhan | ⏳ Belum diuji: mohon laporkan hasil Anda |

> **Tidak berafiliasi dengan MaxxECU / Maxxtuning.** Repo ini tidak berisi software MaxxECU, FTDI, atau Microsoft. Anda mengunduh MTune sendiri dari maxxecu.com. Tuning mesin bisa merusak mesin. Simpan salinan map sebelum menulis apa pun ke ECU, dan baru tulis map setelah koneksi terlihat stabil.

## Instal cepat

Buka **Terminal** (tekan **⌘ Space**, ketik `Terminal`, tekan Return), tempel baris ini lalu tekan Return:

```bash
curl -fsSL https://raw.githubusercontent.com/andikasulis/maxxecu-macos/main/install.sh | zsh
```

Selesai. Installer akan:

1. memeriksa Mac Anda: macOS 11 atau lebih baru, ruang kosong sekitar 4 GB; di Apple Silicon, installer menawarkan pemasangan Rosetta 2 kalau belum ada (macOS bisa meminta password Anda untuk itu);
2. mengunduh MTune terbaru dari maxxecu.com, atau memakai `MTune-Installer-*.msi` yang sudah ada di folder **Downloads**;
3. memasang Wine dan MTune, menyiapkan bridge USB, lalu menambahkan **MaxxECU MTune** ke `~/Applications`.

Prosesnya 5 sampai 10 menit, tergantung kecepatan internet. Tidak perlu apa-apa lagi: tanpa Homebrew, tanpa Xcode. Aman dijalankan ulang, dan menjalankannya lagi sekaligus memperbarui semuanya, termasuk ke MTune versi baru.

- **File .msi ada di tempat lain?** Berikan path-nya: `curl -fsSL …/install.sh | zsh -s -- ~/path/ke/MTune-Installer-1.162.1.msi`
- **Sudah memakai [link-ecu-macos](https://github.com/andikasulis/link-ecu-macos)?** Wine-nya dipakai ulang, jadi tidak ada unduhan besar.

## Membuka MTune

- **Spotlight:** tekan **⌘ Space**, ketik `MTune`, lalu tekan Return.
- **Launchpad:** klik **MaxxECU MTune**.
- **Finder:** tekan **⌘⇧H**, buka **Applications**, klik dua kali **MaxxECU MTune**. Seret ke Dock supaya lain kali tinggal sekali klik.

Untuk tersambung: nyalakan ECU, colokkan kabel USB, lalu buka MTune. MTune menemukan ECU sendiri; tidak ada COM port yang perlu dipilih. Pembukaan pertama butuh sekitar satu menit (layar pembuka berhenti lama di "updating version display"); pembukaan berikutnya lebih cepat.

## Cara kerjanya

MTune adalah program .NET. Ia berbicara dengan chip USB ECU, FTDI FT230X (`0403:9728`), lewat library D2XX dari FTDI (`ftd2xx64.dll`). Library FTDI butuh driver Windows dari FTDI, yang tidak bisa berjalan di Wine. Jadi:

```
MTune ── FTD2XX_NET.dll ── ftd2xx64.dll (repo ini) ──TCP 127.0.0.1:9728── ftdi-bridge ── libftdi/libusb ── FT230X ── ECU
           (FTDI, .NET)      (Windows, di Wine)                             (native macOS)
```

- **`bridge/ftd2xx64.dll`** menggantikan DLL FTDI di folder MTune (aslinya disimpan sebagai `ftd2xx64.dll.orig`). DLL ini punya ke-55 fungsi `FT_*` yang dicari wrapper .NET dari FTDI, dan meneruskannya ke bridge.
- **`bin/ftdi-bridge`** adalah program macOS native (universal: Apple Silicon dan Intel, macOS 11+) yang memegang perangkat USB lewat libftdi. Satu thread pembaca per perangkat menampung byte yang masuk seperti driver FTDI, jadi pertanyaan MTune "berapa byte yang menunggu?" langsung terjawab.
- **`scripts/mtune`** (yang dijalankan app) menyalakan bridge, memasang kembali DLL bridge kalau update MTune mengembalikan DLL FTDI, menjalankan MTune, lalu mematikan bridge saat MTune ditutup.
- **.NET** berasal dari wine-mono, yang sudah ikut bersama Wine. Tidak perlu memasang .NET dari Microsoft.
- **Driver Windows dari FTDI**, yang coba dipasang oleh installer MTune, dilewati: driver itu tidak bisa jalan di Wine (akan berhenti di kotak "DPInst.exe does not execute"), dan bridge yang menggantikannya.
- **Di Apple Silicon**, Wine berjalan lewat Rosetta 2 dengan satu perbaikan kecil di `wow64cpu.dll`; lihat [wine/README.md](wine/README.md).

Yang dibuat installer: `~/.wine-mtune` (prefix Wine berisi MTune), `~/Applications/MaxxECU MTune.app`, `~/Library/Application Support/maxxecu-macos` (repo ini, kalau dipasang lewat curl), `~/Library/Caches/maxxecu-macos`, dan `~/Applications/Wine MTune.app` kecuali Wine dari link-ecu-macos dipakai ulang.

### Panggilan yang dilakukan MTune

Direkam dengan ECU tiruan (`FTD2XX_TRACE`): daftar perangkat, buka berdasarkan nomor seri, baca info perangkat, 921600 baud 8N1, tanpa flow control, latency timer 4 ms, timeout 300 ms, lalu tulis dan baca. MTune tidak pernah memprogram EEPROM FT230X; DLL ini pun menolak penulisan EEPROM.

## Kalau ada masalah

- **MTune menampilkan DISCONNECTED padahal ECU tercolok.** Cek log bridge, `~/Library/Logs/maxxecu-macos/bridge.log`: harus ada tulisan `1 FTDI device(s) present`. Kalau 0, coba kabel atau port lain. Lalu tutup MTune, buka lagi, dan cek lagi.
- **Melihat setiap panggilan USB.** Tutup MTune, lalu jalankan dari Terminal:
  ```bash
  FTD2XX_TRACE='Z:\tmp\ftd2xx-trace.txt' FTDI_BRIDGE_LOG=1 ~/Library/Application\ Support/maxxecu-macos/scripts/mtune
  ```
  Panggilan DLL tercatat di `/tmp/ftd2xx-trace.txt`, dan panggilan bridge di `~/Library/Logs/maxxecu-macos/bridge.log`. Mohon lampirkan keduanya saat membuka issue.
- **MTune kadang butuh satu-dua menit untuk terbuka.** Di Wine, kira-kira separuh start MTune berhenti selamanya di layar pembuka ("MTune is updating version display…"). Ini juga terjadi dengan DLL asli FTDI, jadi bukan karena bridge USB, dan tidak bisa dihindari lewat jaringan atau pengaturan. Log MTune selalu berhenti tepat setelah `UpdateShortcutsTreeView`; pada start yang berhasil, jendela utama (`page show time`) muncul satu detik kemudian. Kemungkinan besar ada pesan antara thread layar pembuka MTune dan jendela utamanya yang hilang di Wine. Launcher memantau hal ini dan menjalankan ulang MTune sendiri, maksimal 5 kali, sekitar 35 detik per percobaan. Setiap restart dicatat di `~/Library/Logs/maxxecu-macos/bridge.log`; output MTune sendiri ada di `mtune.log` di folder yang sama.
- **Pesan scan Wi-Fi di log** (`WlanRegisterNotification … not implemented`) tidak berbahaya: Wine tidak punya API Wi-Fi. Koneksi lewat modul Wi-Fi MaxxECU belum didukung.

## Build

```bash
make -C bridge                  # bridge/ftdi-bridge (butuh libftdi, libusb) dan ftd2xx64.dll (butuh mingw-w64)
bridge/build-universal.sh       # bin/ftdi-bridge dan bin/exe-icon, universal dan mandiri (butuh cmake)
make -C bridge test/ft-test.exe
python3 -I bridge/test/fake-bridge.py &   # MaxxECU tiruan yang memantulkan data yang dikirim
WINEPREFIX=~/.wine-mtune wine bridge/test/ft-test.exe   # jalankan dari bridge/, di sebelah ftd2xx64.dll
```

Installer memakai file jadi supaya pengguna tidak perlu compiler: `bridge/ftd2xx64.dll`, `bin/ftdi-bridge`, `bin/exe-icon`, dan `wine/wow64cpu-rosetta.dll`. CI mem-build ulang dan memeriksa semuanya. CI juga menjalankan installer lengkap seperti pengguna biasa di Apple Silicon dan Intel, termasuk mengunduh MTune, lalu menjalankan MTune bersama bridge.

## Uninstall

```bash
curl -fsSL https://raw.githubusercontent.com/andikasulis/maxxecu-macos/main/install.sh | zsh -s -- --uninstall
```

Installer menampilkan apa saja yang akan dihapus dan bertanya dulu. Wine hanya dihapus kalau dipasang oleh installer ini (Wine milik link-ecu-macos tetap ada). File yang Anda simpan di folder Mac sendiri tetap ada.

## Kredit

- `ftdi-bridge` dan transport DLL-nya berbasis bridge FTDI di [hardparking/link-ecu-linux-tuning](https://github.com/hardparking/link-ecu-linux-tuning) (MIT), yang juga menyediakan patch Rosetta untuk Wine.
- Build Wine oleh [Gcenx](https://github.com/Gcenx/macOS_Wine_builds); .NET oleh [wine-mono](https://gitlab.winehq.org/mono/wine-mono).

Lisensi MIT, lihat [LICENSE](LICENSE).
