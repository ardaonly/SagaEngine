<!-- SPDX-License-Identifier: MPL-2.0 -->
# Saga Clone

**Tasarım önerisi · Creator · 2D ve 3D · `com.saga.clone`**

Bir düğmenin üstünde iki saniye dur, zıpla, ikinci düğmeye koş. **İz bırak** dediğinde bir kopyan dört saniye öncesine dönüp bunları tekrarlasın. Sen üçüncü düğmeye geç. İstersen bu kez kopyanın içine geçip döngüyü tam zıpladığı yerde değiştir.

## İlk uygulama

Çevrimdışı sürüm için canlı kopyalar, görsel sürüler, hareket kayıtları ve kontrol devri kodlandı. Kullanılabilen çağrılar ve üç plaka örneği [SagaWiki’de](../../SagaWiki/library/scripting/clone.md). Motor derlemesi ve çalışma zamanı doğrulaması GitHub’da yapılacak.

- `Clone.Draw("kanat", 4, 0.6f)` uçuş rotasını eşit mesafeli noktalara böler. Gruptaki görüntüler 0,6 saniyede çizime yerleşir.
- `Clone.StepInto("iz", "bedenler")` bir izden canlı beden üretip denetimi sonraki güncellemede aktarır. Girdiyi `Clone.HasControl()` ile sınırlandır. Kamera hedefini oyun seçer.
- `Clone.Split` ve `Clone.Gather` isimli sayıları dağıtır ve toplar. Eşya sahipliği, eylem kaydı ve otomatik kamera geçişi ilerideki aşamalar için tasarlandı.
- İlk sürümde oluşturma çağrıları senkron çalışır ve dönüş tipi `void` olur. Son başarılı nesne için `Clone.Last`, hata için `Clone.LastError` okunur. Görüntülerde çizilebilir alt ağaç kullanılır. Aile başına toplam 32 üye, sahne başına 256 görüntü ve 8.192 toplam düğüm sınırı vardır.

Aşağıdaki tasarımın ileri aşamalarında önerilen seçeneklerin tümü ilk sürümde yer almıyor. Aynı klasördeki `clone-lab.html` tarayıcıda çalışan bir hareket ve etkileşim provası. İlk denemede A’da iz bırak, B’ye git, B’de biraz bekleyip ikinci izi bırak ve C’ye geç. İki izin de kendi plakasına bastığı an kilit açılır. Etrafta uçan küçük kopyalar plakalara basamaz.

## Bir blokla başla

Creator’da bir nesneden **Klonlar** paletini aç. İlk bakışta altı blok görünür. Bir sayıyı veya nesneyi metin yazarak ya da sahneden seçerek değiştirebilirsin.

| Blok | C# karşılığı | Davranış |
| --- | --- | --- |
| Kendimden bir klon oluştur | `Clone.Create()` | Aynı yerde bağımsız bir canlı klon ister. |
| [Arı] nesnesinden [6] tane oluştur | `Clone.Spawn("Arı", 6, "kanat")` | Kaynak Arı, komutu veren nesne grubun yöneticisi olur. |
| Klon olarak başladığımda | `OnCloneStart()` | Yeni canlı klonda bir kez çalışır. |
| Klon muyum? | `Clone.IsClone` | Paket tarafından oluşturulan kopyayı tanır. |
| [3] saniye sonra bu klonu sil | `Clone.DeleteAfter(3)` | Oyun saatine göre çalışır. Sıfır, bu adımın sonudur. |
| Bu klonu sil | `Clone.DeleteSelf()` | Asıl nesne üzerinde hiçbir işlem yapmaz. |

Bir komutun yanındaki küçük ok **Adet, grup, ömür, başlangıç değerleri, düzen ve temas** seçeneklerini açar. Blok daraltıldığında değişen değerler görünür kalır. Örneğin `8 × kendim · halka · yalnızca görüntü`. **Klonlarım** buradaki davranışın yönettiği grupları ifade eder. Aynı sahnede iki oyuncu “kanat” adını kullanabilir.

### İlk oyun

Karakterin başlangıcına ve klonun başlangıcına birer blok yerleştir. Bu örnekte altı bağımsız kopya farklı zamanlarda kaybolur. Aynı konumda üst üste görünmemeleri için başlangıç noktaları halka şeklinde seçilir.

```csharp
using SagaEngine.Scripting;

public sealed class Fireflies : SagaBehavior
{
    public override void OnStart()
    {
        Clone.CreateRing(6, 2f, "ateşböcekleri");
    }

    public override void OnCloneStart()
    {
        Clone.DeleteAfter(2f + Clone.Slot * 0.4f);
    }
}
```

`Slot` ilk grup içinde 1’den başlar. Bu örnekte ilk klon 2,4 saniye, sonuncu 4,4 saniye yaşar. **Halkada oluştur** yalnızca doğum yerlerini belirler. **Yörüngede tut** sürekli hareket verir.

## Kopyaya ne kadar yetki vereceksin?

| Tür | Kendi davranışı | Dünya ile teması | Kullanım |
| --- | --- | --- | --- |
| **Görüntü** | Yok | Yok | Art görüntü, kalabalık, kanatlar, hologram |
| **Yankı** | Kayıt oynatıcı | İzin verilen algılayıcılar ve işaretler | Zamana dayalı bulmaca, dans, geçmişteki oyuncu |
| **Canlı** | Ayrı C# örneği | Seçilen fizik profili | Düşman, yardımcı, mermi, bölünen yaratık |

Görüntü bir çizim kaydıdır. Tam nesne kimliği, fizik gövdesi, mikrofon, kamera veya oyun mantığı almaz. Yankı varsayılan olarak yalnızca “yankı kabul et” seçilmiş anahtarlarla etkileşir. Canlı klonun kendi canı, hızı ve ömrü vardır. Creator önizlemesi üç türü farklı simgelerle gösterir. Aynı oyunda üçü birlikte kullanılabilir.

## Altı imza mekaniği

### 1. İz bırak ve geçmişine katıl

- **Son [4] saniyemi hatırla** hareketi, yönü, görünür animasyon karesini ve özellikle işaretlenmiş eylemleri döngüsel bir belleğe yazar. Kayıt açıkken her klon için ayrı geçmiş tutulmaz.
- **[4] saniyelik iz bırak** son aralığı sabitler. Bir kez oynat, tekrarla, sondan başa oynat veya müzik kutusu gibi ileri geri sar. Eksik geçmişte ilk poz bekletilir. Eksik kısımda eylem uydurulmaz.
- **Bu anı [kolu çek] olarak işaretle** yalnızca izin verilen komutu kaydeder. Aynı işaret bir turda bir kez iletilir. Geri sararken ve zaman çizgisinde gezinirken tetiklenmez.
- **İzimi [köprü] nesnesine göre oynat** hareketli zeminde yerel koordinat kullanır. Dayanak kaybolursa son geçerli dünya dönüşümü sabitlenir.
- **Bu izden devam et** oynatmayı seçilen karede durdurur, güvenli bir konumda canlı bir beden açar ve denetimi aktarır. Eski kaydı saklayabilir veya o noktadan sonra yeni bir dal kaydedebilirsin.

Bir iz sandıktan para topladı diye ödül yeniden verilmez. Kapı anahtarı basılı kalmayı kabul edebilir. Puan, envanter, kayıt yazma ve ağ komutları otomatik oynatılmaz. Döngü başa sararken iki uç arasındaki alan taranmaz. Eski temaslar bırakılır, ilk karedeki temaslar yeniden hesaplanır.

### 2. Bedenden bedene

**Bir sonraki klonuma geç** ile uçurumun diğer tarafındaki kopyanı yönet. Vücutlar yerinde kalır. **Klonumla yer değiştir** ise iki gövdenin yerlerini değiştirir, denetimi aynı bedende tutar. İkinci işlem iki hedef de boşsa tek adımda yapılır.

Denetimi devrederken eski beden için bekle, beni takip et veya son hareketimi tekrarla seçilir. Kamera yalnızca takip hedefi eski bedense yeni hedefe geçer. İki beden aynı tuşu aynı karede işlemez. Yeni beden silinirse önce yaşayan asıl bedene, sonra izinli en eski canlı üyeye dönülür. Hiçbiri yoksa **Kontrol edilecek beden kalmadığında** olayı çalışır.

### 3. Bir kişilik orkestra

**Her klon bir öncekini [0,25] saniye geriden izlesin** komutuyla tek hareketten dalga üret. Kuyruk tek geçmişi paylaşır. Sekiz kopya için son kopyanın gecikmesi iki saniyedir. Dört saniyelik belleğin yetmediği ayarda Creator gerekli süreyi gösterir.

**Gruba [parla] gönder, aralık [0,08] saniye** seçildiğinde üyeler sırayla yanar. Sırayı tersine çevirebilir, merkezden iki uca açabilir veya belirli bir tohumla karıştırabilirsin. Mesaj anında üye listesi sabitlenir. Sonradan doğanlar eski mesajı almaz. Silinenlerin sırası atlanır.

### 4. Form değiştiren sürü

Halka, kama, çizgi, çift sarmal, küre ve **çizdiğim şekil** seçenekleri aynı grubun farklı hedef konumlarını belirler. Creator’da bir kalp çiz, kanatları düşmanın etrafında kalbe dönüştür, sonra tek komutla kalkan yap. Çizgi eşit yay uzunluklarına bölünür. Kapalı şekillerde ilk yuva işaretlenebilir.

**[0,6] saniyede şekil değiştir** üyelerin kimliğini, canını ve bekleyen mesajlarını korur. İlk sürümde yuvalar sabit sırayla atanır. Grupta bir boşluk açılınca **yerini koru** ya da **boşluğu kapat** seçilebilir. Diziliş sırası değişse bile doğum numarası sabittir.

**Dağıl** üyeleri dışa salar. **Toplan** yalnızca yaşayanları geri çağırır. Görüntüler doğrudan hareket eder. Fizikli canlı üyelerde hedef hızı, ivme ve engel davranışı seçilir. Tek bir hareketi aynı anda hem fizik hem Tween hem de formasyon yazamaz.

### 5. Ayna ailesi

Bir nesneyi ayna düzlemi seç. Yatay, dikey ya da her iki eksenle dört kişilik bir bulmaca kur. Konum ile yönü ayrı bağla. **Ben sağa yürüyünce o sola yürüsün, ama ikimiz de imlece bakalım.** Eylemler için ayrı düğmeler kullan. Yalnızca hareketi bağlamak saldırıyı çoğaltmaz.

2D’de sahnenin XY düzlemi, 3D’de varsayılan olarak XZ zemini kullanılır. Eğik aynada düzlemin normali konum ve ileri yönü yansıtır. Görünüşü ters çevirmek fizik gövdesine negatif ölçek yazmaz. İki klon birbirini kaynak seçerse Creator döngüyü işaretler ve son bağlantıyı reddeder.

### 6. Bölün, özellik aktar, birleş

Bir balçık vurulunca iki yavruya ayrılsın. Her nesilde boyut küçülsün. Her üçüncü yavru ışık saçsın. Yalnızca bir tanesi anahtarı taşısın. Creator’daki **Bölünme** bloğunda her özellik için ayrı bir kural vardır.

| Alan | Seçim | Örnek |
| --- | --- | --- |
| Can | Paylaştır | 9 can iki yavruya 5 ve 4 olarak gider. |
| Renk | Kopyala ve değiştir | Kaynağın tonundan tohuma bağlı küçük bir sapma verilir. |
| Anahtar | Birine devret | İlk yaşayan uygun yavru alır. |
| Bekleme süresi | Sıfırla | Davranışın kendi başlangıç değerine döner. |
| Takım skoru | Ortak | Tek oyun değeri korunur. |

**Birleş** yaşayan üyelerin tanımlı değerlerini hedefte toplar. Örneğin toplam can üst sınıra kadar korunur, en yüksek hız seçilir, anahtar tek sahibinde kalır. Hedef yoksa veya işlem tamamlanamıyorsa kaynaklar korunur. Bölünme ve birleşme için yarım işlem yoktur.

## Aynı bloklardan üç beklenmedik oyun

**Kendi kendini onaran köprü.** Uçurumun bir ucundan diğerine çizgi çiz. On iki canlı taş, çizginin yuvalarına yerleşsin. Bir taş kırıldığında kalanlar yerini korusun. En eski yedek taş, boş yuvaya uçsun. Oraya yerleşince fizik gövdesi sabitlensin. Oyuncu kalan yedeklerini köprüde mi yoksa karşıdaki kapının ağırlıklarında mı kullanacağına karar versin.

**Kendi saldırını çal.** Bir düşman kılıcını savururken üç ayna görüntüsü hareketi önceden göstersin. İçlerinden biri canlıya dönüşmeden hemen önce parlasın. Oyuncu doğru anda ona geçerse saldırının kalanını kendisi yönetsin. Ön gösterim hasar vermez. Bedene geçiş, sahnenin açıkça izin verdiği o tek kopyada mümkündür.

**Geçmişinin üzerine çal.** Her dört saniyede bir önceki turuna bir hareket ekle. İlk iz bir platformu yükseltsin, ikincisi yükselen platformda aynayı çevirsin, üçüncüsü ışık köprüsünü açsın. Bir turu beğenmezsen yalnızca o izi değiştir. Diğer izler aynı zaman çizgisinde devam eder. Bu tarifte ortak başlangıç vuruşu seçilir. Üç plaka provasında her iz kendi bırakıldığı anda başlar.

## Creator’da gelişmiş bloklar

| Çekmece | Örnek bloklar |
| --- | --- |
| Kimlik | Klon numaram · Gruptaki sıram · Neslim · Beni kim kopyaladı · İlk kaynağım · Şu anda yönetiliyor muyum |
| Olay | Klonum hazır olduğunda · Klonum silindiğinde · Grubum boşaldığında · Bir gruptan çağrı geldiğinde · Denetimi aldığımda · Klon isteğim reddedildiğinde |
| Seçim | En yakını · Son doğan · Tek sıralılar · İlk nesil · Canı %30’un altında olanlar · Şu alanın içindekiler |
| Grup | Adlandır · Seçime mesaj gönder · Her üyede çalıştır · Hareketi durdur · Serbest bırak · Seçimi sil |
| Bağ | Rengi izle · Ölçeği izle · Konumu gecikmeli izle · Bağlantıyı kopar · Bana bak · Hedefi sar |
| Geçmiş | Hatırla · İz bırak · Bir kere oynat · Ters oynat · Eylemi işaretle · Bu andan devam et |
| Kural | Ömrü belirle · Dokunabileceği katmanı seç · Kaynak silinirse yapılacak işlem · Nesil sınırı · Aile sınırı |

**Klonları izle** görünümü sahneyi durdurup bir kopyanın kaynağına dönmeyi sağlar. Aile ağacında doğum numarası, grup, beden türü, nesil, kalan ömür ve son komut görünür. Bir örneğe tıklandığında onu oluşturan blok seçilir. Örnek uyarı metni şöyledir.

> “Kanat” grubu 8 yeni üye istedi. Ailede 3 boş yer kaldı. İstek uygulanmadı. Daha küçük bir grup oluşturabilir veya “sığdığı kadar” seçebilirsin.

## Önerilen C# yüzeyi

`clone.highlevel` modülü `SagaScript.Clone` üzerinden kolay komutları ve Visual Blocks olaylarını sağlar. `clone.lowlevel` açıkken C# tarafında kimlik, toplu seçim, diziliş örnekleme, aktarım kuralları ve kayıt zaman çizgisi erişilebilir. İleri modül yüksek seviyeli modüle bağlıdır.

```csharp
using SagaEngine.Scripting;

public sealed class ThreeSwitches : SagaBehavior
{
    public override void OnStart()
    {
        Clone.Remember(4f);
        Clone.Visuals(8, "kanat");
        Clone.Orbit("kanat", 2f);
    }

    public override void OnUpdate(float dt)
    {
        if (Input.IsPressed("LeaveEcho"))
            Clone.Loop(4f, "iz");

        if (Input.IsPressed("Recall"))
            Clone.Clear("iz");
    }
}
```

Bu davranış oyuncunun normal hareket kodunun yanında çalışır. `LeaveEcho` ve `Recall` proje girdileridir. Prova iki iz ile sınırlıdır. Oyundaki “iz” grubuna aynı sınır Creator’dan konabilir. `Clone.Visuals` ve hemen arkasındaki düzen komutu sırayla uygulanır.

| İşlem | Sözleşme |
| --- | --- |
| `Create`, `Spawn`, `CreateRing`, `Visuals`, `Loop` | Bir `CloneRequest` döndürür. Kabul edilen istek doğum adımında tamamlanır. Hazır olayı istek kimliğini taşır. Henüz doğmamış bir gövdeye yazılmaz. |
| `Orbit(group, radius)`, `Spiral(group, radius)`, `Trail(group, gap)`, `MirrorXY(group, pivot)` | Grubun hareket kuralını değiştirir. Provada Ayna nesnesinden geçen iki eksen ve üç görüntü kullanılır. |
| `Clone.Number`, `Slot`, `Generation` | Sırasıyla ailede değişmeyen doğum numarası, başlangıç yuvası ve kaynaktan derinlik. Asılda üçü de sıfırdır. |
| `Clone.Source`, `Clone.Original`, `Clone.IsControlled` | Doğrudan kaynak, ilk kaynak ve denetim durumu. Silinmiş nesne için geçersiz tutamaç döner. |
| `Count(group)`, `Send(group, message, gap)`, `Clear(group)` | Yöneticinin kendi grubunu hedefler. Silinmekte olanlar sayıya girmez. |
| `DeleteSelf()`, `DeleteAfter(seconds)`, `TakeControl(member)` | Uygunsuz hedefte başarısız olur. Bir silme isteği ikinci bir kaldırma olayı üretmez. |

## Motor sözleşmesi

### Mevcut davranış nasıl korunur?

Bugün [Copy ve CopyAt](../../SagaWiki/library/scripting/game-logic.md#copies) yeni nesnenin normal başlangıcını çalıştırıyor. [C++ kopyalama kodu](../../Engine/Source/Runtime/Scripting/Private/SagaEngine/Scripting/WorldStateScriptWorld.cpp) alt ağacı oluşturuyor. [RuntimeWorld](../../Engine/Source/Programs/SagaRuntime/Private/RuntimeScriptWorld.cpp) görünüş, gövde ve davranış tanımlarını taşıyor. Oyuncu şablonlarında da aynı yol kullanılıyor.

1. `Copy`, `CopyAt`, `World.Clone`, `Self.Clone` ve oyuncu şablonlarının anlamı paket etkin olsa da korunur. Klon kimliği ada eklenen metinden çıkarılmaz. Yalnızca yeni komutlar bir aile kaydı açar.
2. C++ kaynak, yönetici, aile, nesil, grup ve zaman sınırını istekte saklar. Bir kök ve altındaki parçalar tek üye sayılır. Alt ağaçtaki her nesne ayrıca kaynak bütçesine girer. Kamera sahipliği ve sahneye özel giriş bağları kopyalanmaz.
3. Her canlı davranış için yeni C# örneği oluşturulur. Sahne ayarları ve açıkça seçilen başlangıç alanları `OnCreate` öncesinde yerleştirilir. `OnCreate` ortak hazırlıktır. Yeni paketle üretilen canlı üyenin davranışlarında `OnStart` yerine `OnCloneStart` çağrılır. Alt nesnelerde de bu kural geçerlidir. Başlangıç isteyen eski davranışlar için nesne başına **Normal başlangıç** seçilebilir. İki başlangıç olayı birlikte çalışmaz.
4. Bir davranış başlangıçta tekrar üretim istiyorsa sonraki sabit oyun adımına alınır. Klonların kendi klonlarını oluşturması varsayılan olarak kapalıdır. Açıldığında aile, nesil ve adım sınırları birlikte uygulanır. Bu kural `OnCreate` ve mesaj olayları için de geçerlidir. Paket klonlarının eski kopyalama çağrılarıyla bu sınırları aşmasını önlemek için sayaç, oluşturma komutunu veren davranışa da bakar.
5. Komutlar bir adımın başında tek sıra halinde alınır. Bütçe ayır, oluştur, alanları bağla, başlat, hazır olaylarını sırala, hareket ve temasları işle, silmeleri tamamla. Olay içindeki yeni doğumlar sonraki adıma kalır. Hazır olayları gönderilmeden silinmiş üyeler atlanır. Aynı adımda tekrar dolan bir grup boşaldı olayı üretmez.
6. Silme isteği üyeyi hemen yeni seçimlerden çıkarır. Son temaslar kapatılır. Canlı davranışın mevcut `OnDestroy` olayı bir kez çalışır. Sonra yöneticiye silinen kimliği ve neden iletilir. Sahne kapanırken yeni doğum kabul edilmez.

Orijinal silinince varsayılan olarak bağlı görüntüler ve izler kapanır, bağımsız canlılar yaşamaya devam eder. Yöneticisi silinen grubun komutları iptal edilir. Canlılar kaynak kimliğini kayıtlarda saklar, yeni yönetici açıkça atanabilir. Grup adının başka bir oyuncuda aynı olması yetki vermez.

### C++ ve C# nerede buluşur?

| Bağlantı noktası | Tasarım kararı |
| --- | --- |
| [C++ dünya işlemleri](../../Engine/Source/Runtime/Scripting/Private/SagaEngine/Scripting/CSharpScriptHostEntityCallbacks.cpp) | Yeni isteğin izinlerini ve bütçesini yer ayırmadan doğrula. Bir alanı sadece kopyalamak, o alanı okuma ya da yazma yetkisi kazandırmaz. |
| [RuntimeScriptSession](../../Engine/Source/Programs/SagaRuntime/Private/RuntimeScriptSession.cpp) | Doğum kuyruğunu sabit adımda boşalt. Kaynak ve kopya eşleşmesini davranış örneği oluşturulmadan önce hazırla. Sahne kimliği değişince tüm eski istekleri geçersiz kıl. |
| [NativeBridge](../../Engine/Managed/SagaScript.RuntimeBridge/NativeBridge.cs) ve [SagaScript](../../Engine/Managed/SagaScript.RuntimeBridge/SagaScript.cs) | Üye bilgisini `OnCreate` öncesinde yerleştir. Hem `RunStart` hem ertelenmiş `EnsureStarted` aynı başlangıç seçicisini kullanır. |
| [ProjectWorker](../../Tools/SagaScript/src/ProjectWorker.cs) ve [BehaviorBlocks](../../Tools/SagaScript/src/BehaviorBlocks.cs) | Yeni olayları erişim analizinin başlangıç noktalarına ekle. Blokların iki yönde aynı C# çağrılarına dönüşmesini denetle. |

### Veri, zaman ve fizik

- Aktarılacak sayılar, metinler, renkler ve vektörler Creator’dan işaretlenir. Liste aktarımı bağımsız içerik kopyası alır. Canlı C# nesne grafiği, statik alan, görev, ağ kimliği ve yerel kaynak tutamaçları taşınmaz. Alt ağaçtaki izinli iç referanslar yeni karşılıklarına bağlanır. Dinamik alan eşleşmesi için SagaScript derleme aşamasında açık bir aktarım şeması üretilebilir.
- **Bir kere devral** doğumdaki değeri saklar. **İzle** kaynağın son tamamlanmış adımını okur. **Ortak** bilinçli olarak tek bir aile değerine bağlanır. İzlenen özellik elle değiştirildiğinde yalnızca o kanalın bağı çözülür.
- Varsayılan saat simülasyon saatidir. Duraklatmada kayıt, ömür, gecikmeli komutlar, temas ve oynatma durur. Yarım hızda dört oyun saniyesi sekiz gerçek saniye sürer. [Time](../../SagaWiki/library/scripting/time.md) paketi hızı değiştirmek için kullanılabilir. Klonlama için zorunlu bağımlılık olmaz.
- [ScriptReplay](../../Engine/Managed/SagaScript.RuntimeBridge/ScriptReplay.cs) tek davranışın görsel hareket kaydını oynatıyor. Yeni geçmiş, sabit adım numaralı sınırlı bir tampon ve birden çok okuma imleci gerektirir. Sabitlenen bölümler üzerine yazılmadan önce ayrılır. Son okuyucu gidince bellek bırakılır. Teleport, sarma ve ebeveyn değişimleri süreksizlik olarak kaydedilir.
- Fizikli gövde için kinematik sürme veya kuvvetle takip seçilir. Aynı kanalda ikinci sürücü açık devir gerektirir. İlk adımda kaynakla çakışan gövdeler için yer arama, aile içi çarpışmayı kapatma ya da isteği reddetme seçenekleri vardır.

### Kaynak ve ağ sınırları

Ölçüm için ilk öneri sahne başına 128 canlı kök, 512 canlı alt ağaç nesnesi, 16 yankı ve 1.024 görüntüdür. Bir aile en fazla 32 canlı kök, açık olduğunda üç nesil üretebilir. Adım başına en çok 16 yeni canlı kök kabul edilir. Bunlar test edilmesi gereken tasarım değerleridir. Proje daha düşük sınırlar seçebilir.

- Bellek, kayıt saniyesi, bekleyen komut ve aile başına üretim için de tavan gerekir. Ön kontrol reddederse varsayılan işlem hiçbir üye eklemez. **Sığdığı kadar** seçeneği oluşturulan gerçek sayıyı döndürür. Bölünme ve birleşme bu seçeneği kullanmaz.
- [RuntimeWorld](../../Engine/Source/Programs/SagaRuntime/Private/RuntimeScriptSession.h) silinen nesnelerin dizinlerini saklıyor. Eşzamanlı canlı sayısını sınırlamak uzun maçlarda tek başına yetmez. İlk sürümde toplam oluşturulan düğüm sayısını da izle ve sınırla. Uzun vadede nesil doğrulamalı yeniden kullanım, ağ ve eski tutamaç testlerinden sonra açılabilir. Görüntüleri tam ECS kopyası oluşturmadan çiz.
- İlk hedef çevrimdışı oyun. Ağ oturumunda desteklenmeyen işlem açık hata döndürür. Sonraki aşamada canlı doğum, yetki devri, dokunma ve ödül sunucuda doğrulanır. İstemci yalnızca kendi izinli isteklerini gönderir. Görsel kopyalar yerelde kalabilir.
- [Mevcut ağ yolu](../../Engine/Source/Programs/SagaRuntime/Private/RuntimeNetSession.cpp) kaynak, başlangıç ve adet üzerinden kopya kuruyor. Aile kimliği, kayıt başı, eylem izinleri, sürüm ve sonradan katılan oyuncunun durumu ayrıca tasarlanır. İstemcideki görüntü sayısını azaltmak sunucudaki oynanışı etkilemez.

### Entegrasyon ve kabul kapıları

| Sıra | Çıktı | Geçtiğini nasıl anlarız? |
| --- | --- | --- |
| 1 · Canlı | C++ aile kaydı, C# olayları, altı temel blok, grup, ömür, kaynak sınırları | Bir asıl altı üye üretir. `OnStart` bir, `OnCloneStart` altı kez çalışır. Eski Copy testi aynı sonucu verir. Sürekli üretim sınırda durur. |
| 2 · İz | Hafıza, yankı sensörü, üç plaka örneği | İki iz ve asıl kapıyı açar. Görüntü açamaz. Zaman durunca sayaç ilerlemez. Sarma sırasında fazladan dokunma veya ödül gelmez. |
| 3 · Sürü | Görüntü çizimi, ayna, gecikme, çizilmiş formasyon, grup mesajı | Şekil değişince doğum numarası korunur. Aynı hareket iki defa çalıştırılınca aynı sırada mesaj çıkar. Silinmiş yuva hata vermez. |
| 4 · Devir | Beden değişimi, geçmişten dal alma, kalıtım, bölünme, birleşme | Tek tuş iki beden tarafından tüketilmez. Yetersiz alanda takas iptal edilir. 9 can ve tek anahtar bölünme ile birleşmenin sonunda korunur. |
| 5 · Ağ ve yük | Sunucu otoritesi, geç katılım, uzun süreli ölçüm | İki istemci aynı canlı grubu görür. Yetkisiz devir reddedilir. Tekrarlı doğum ve silmede kayıt, olay ve ayrılmış yuva sayıları ölçülür. |

Her aşamada `Engine/Distribution/Packages/com.saga.clone` yüzeyi, `SagaScript.RuntimeBridge`, `ProjectWorker`, `BehaviorBlocks`, paket görünürlüğü, editör paleti ve SagaWiki birlikte güncellenir. C# ile blokların aynı komutu üretmesi, modül kapalıyken erişimin reddi, sahne geçişinde temizleme ve eski proje uyumu GitHub’daki testlere eklenir.
