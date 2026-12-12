# VisionNode-32

Wi-Fi камера на ESP32-CAM (AI-Thinker, OV2640) с платой ESP32-CAM-MB: своя прошивка с веб-интерфейсом и печатный корпус со сменными креплениями.

## Состав

```
firmware/        прошивка (PlatformIO, Arduino-ESP32): поток MJPEG, снимки, microSD,
                 таймлапс, настройка Wi-Fi, обновление по воздуху — см. firmware/README.md
hardware/case/   корпус v4 (CadQuery): корпус, скоба с быстросъёмным разъёмом,
                 магнитное основание, струбцина, прищепка — см. hardware/case/README.md
  stl/           готовые детали для печати
  images/        превью сборки
```

## Быстрый старт

В VS Code открывайте `VisionNode-32.code-workspace`: PlatformIO найдёт проект в `firmware/`. Если открыть корень как папку, расширение создаст в нём пустой проект-шаблон.

```bash
cd firmware
pio run -t upload        # прошить по USB через MB
pio device monitor       # адрес камеры в логе
```

Первый запуск: сеть `ESP32-CAM-XXXX` (пароль `esp32cam`) → `http://192.168.4.1/` → вкладка «Сеть».

Корпус: печатать STL из `hardware/case/stl/` (Bambu Lab A1 mini, без поддержек; ориентация и крепёж — в README корпуса).

## Дальше

- Моторизованные основания (поворот/наклон) с собственным контроллером ESP32-C3 Super Mini — вторая прошивка, модели оснований. План — в `hardware/case/README.md`, раздел «Что делать дальше».
