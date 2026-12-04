# Ghost Hunter Pro
## Hayaletlerden korkma, onları avla.

![Ghost Hunter Pro](docs/screenshot.png)

## Açıklama

**Ghost Hunter Pro**, bilgisayarında kalan oyun artıklarını (kayıt dosyaları, ayar dosyaları, crack kalıntıları vb.) bulup temizlemene yardım eden bir masaüstü uygulamasıdır.

Bu sürüm, [MarchTheDev/GhostHunterPro](https://github.com/MarchTheDev/GhostHunterPro) projesinin bir kopyasıdır ve şu değişiklikleri içerir:
- **Sade, siyah-beyaz arayüz:** Varsayılan tema "Mono", yazı tipi klasik Georgia.
- **C++ sürümü (`native/`):** Uygulamanın aynı arayüzü ve aynı verileri kullanan C++ (WebView2) sürümü. Python gerektirmez, tek bir `.exe` dosyasıdır (~6 MB) ve kütüphane taraması yaklaşık 2 kat daha hızlıdır.

## Özellikler
- Oyunu **adıyla** veya **Steam AppID** ile ara
- Bir oyuna ait bilinen artık klasörleri gör
- Bilgisayarda bulunan artıkları görsel bir **Kütüphane** içinde incele
- Görmek istemediğin oyunları kütüphaneden gizle
- Artık klasörlerini doğrudan Dosya Gezgini'nde aç
- Seçili artıkları veya bir oyunun tüm artıklarını sil
- Silmeden önce yedek al
- Son aramaların kısa bir **geçmişini** tut

## Bölümler
### Ana Sayfa
Arama çubuğuyla belirli bir oyunun artıklarını ara.

### Kütüphane
Bulunan oyunları görsel bir ızgarada gör ve kolayca yönet.

### Ayarlar
Sürüm bilgisini gör, güncellemeleri kontrol et; tema ve yazı tipiyle uygulamayı kişiselleştir.

## İndirme
En kolay yol **[Releases](../../releases)** sayfasıdır. Oradaki `GhostHunterPro.exe` dosyasını indirip çalıştırman yeterli.

Gereksinim: Microsoft Edge WebView2 Runtime (Windows 10/11'de genelde zaten yüklüdür).

## C++ sürümünü derleme
Visual Studio Build Tools (C++) ve [WebView2 SDK](https://www.nuget.org/packages/Microsoft.Web.WebView2) gerekir:

```powershell
powershell -ExecutionPolicy Bypass -File native\build.ps1 -WebView2Sdk <WebView2 SDK klasörü>
```

Çıktı: `native\build\GhostHunterPro.exe`

## Notlar
- **Antivirüs programı uygulamayı virüs olarak işaretleyebilir; bu yanlış alarmdır.** Uygulama AppData gibi klasörlerin içine baktığı ve dosya silebildiği için böyle olabilir.
- Bir şey silmeden önce yolları mutlaka kontrol et.
- Bazı işlemler Yönetici olarak çalıştırıldığında daha iyi çalışabilir.
- Uygulama, dosyaların nerede durduğuna göre hem yerel artıkları hem de mağaza platformlarının (Steam, Epic, GOG) izlerini bulabilir.

## Lisans
Bu proje GNU GPL v3 lisansı ile lisanslanmıştır. Ayrıntılar için [LICENSE](LICENSE.txt) dosyasına bak.

## Yazarlar
- [TheMarch88](https://github.com/MarchTheDev) - Asıl geliştirici
- [Coyloe](https://github.com/Coyloe) - Siyah-beyaz arayüz ve C++ sürümü
