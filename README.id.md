# MaxxECU MTune di Mac (Wine)

Jalankan **MaxxECU MTune**, software tuning untuk ECU MaxxECU, di Mac Apple Silicon atau Intel dengan Wine, tanpa VM Windows. Sebuah bridge USB kecil membuat MTune bisa menjangkau chip USB ECU dari macOS.

🇬🇧 **[Read in English →](README.md)**

| | Status |
|---|---|
| MTune 1.162 berjalan (Apple M1, macOS 26) | ✅ Terbuka, semua menu dan halaman jalan, map offline bisa diedit |
| Bridge USB: MTune menemukan dan membuka ECU, berkomunikasi lewat bridge | ✅ Diuji dengan ECU tiruan |
| Tersambung ke MaxxECU sungguhan | ⏳ Belum diuji: mohon laporkan hasil Anda |
| Mac Intel | Seharusnya sama (Wine berjalan langsung); belum diuji |

> **Tidak berafiliasi dengan MaxxECU / Maxxtuning.** Repo ini tidak berisi software MaxxECU, FTDI, atau Microsoft. Anda mengunduh MTune sendiri dari maxxecu.com. Tuning mesin bisa merusak mesin. Simpan salinan map sebelum menulis apa pun ke ECU, dan baru tulis map setelah koneksi terlihat stabil.

## Instal cepat

1. Unduh installer MTune (`MTune-Installer-x.y.z.msi`) dari [maxxecu.com](https://www.maxxecu.com) → Downloads. Biarkan di folder **Downloads**.
2. Tempel perintah ini di **Terminal**:

```bash
curl -fsSL https://raw.githubusercontent.com/andikasulis/maxxecu-macos/main/install.sh | zsh
```

Installer memeriksa Mac Anda, memasang Wine dan MTune, mem-build bridge USB, lalu menambahkan **MaxxECU MTune** ke `~/Applications`. Prosesnya sekitar 5 menit. Aman dijalankan ulang: langkah yang sudah selesai dilewati. Untuk memasang MTune versi baru, unduh `.msi` barunya lalu jalankan lagi.

- **Sebelum mulai:** Homebrew ([cara memasangnya di Apple Silicon dan Intel](https://github.com/andikasulis/link-ecu-macos/blob/main/docs/homebrew.id.md)) dan Command Line Tools (`xcode-select --install`). Di Apple Silicon, pasang juga Rosetta 2 (`softwareupdate --install-rosetta --agree-to-license`). Installer memeriksa semuanya dan memberi tahu kalau ada yang kurang.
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
- **`bridge/ftdi-bridge`** adalah program macOS native yang memegang perangkat USB lewat libftdi. Satu thread pembaca per perangkat menampung byte yang masuk seperti driver FTDI, jadi pertanyaan MTune "berapa byte yang menunggu?" langsung terjawab.
- **`scripts/mtune`** (yang dijalankan app) menyalakan bridge, memasang kembali DLL bridge kalau update MTune mengembalikan DLL FTDI, menjalankan MTune, lalu mematikan bridge saat MTune ditutup.
- **.NET** berasal dari wine-mono, yang sudah ikut bersama Wine. Tidak perlu memasang .NET dari Microsoft.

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
- **Pesan scan Wi-Fi di log** (`WlanRegisterNotification … not implemented`) tidak berbahaya: Wine tidak punya API Wi-Fi. Koneksi lewat modul Wi-Fi MaxxECU belum didukung.

## Build

```bash
make -C bridge                 # ftdi-bridge (butuh libftdi, libusb) dan ftd2xx64.dll (butuh mingw-w64)
make -C bridge test/ft-test.exe
python3 -I bridge/test/fake-bridge.py &   # MaxxECU tiruan yang memantulkan data yang dikirim
WINEPREFIX=~/.wine-mtune wine bridge/test/ft-test.exe   # jalankan dari bridge/, di sebelah ftd2xx64.dll
```

`bridge/ftd2xx64.dll` ikut di-commit supaya pengguna tidak perlu mingw-w64. DLL ini di-build secara reproducible; CI mem-build ulang dan gagal kalau file yang di-commit berbeda.

## Uninstall

```bash
rm -rf ~/.wine-mtune ~/Applications/"MaxxECU MTune.app" ~/Library/Application\ Support/maxxecu-macos ~/Library/Caches/maxxecu-macos ~/Library/Logs/maxxecu-macos
```

Hapus juga `~/Applications/Wine MTune.app` kalau dibuat oleh installer (Wine milik link-ecu-macos tidak disentuh).

## Kredit

- `ftdi-bridge` dan transport DLL-nya berbasis bridge FTDI di [hardparking/link-ecu-linux-tuning](https://github.com/hardparking/link-ecu-linux-tuning) (MIT), yang juga menyediakan patch Rosetta untuk Wine.
- Build Wine oleh [Gcenx](https://github.com/Gcenx/macOS_Wine_builds); .NET oleh [wine-mono](https://gitlab.winehq.org/mono/wine-mono).

Lisensi MIT, lihat [LICENSE](LICENSE).
