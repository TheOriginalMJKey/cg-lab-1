# Лабораторная работа № 1. Основы 3D-графики

Вариант 5 — сфера примерно на 100 вершин. Приложение на C++20 с Vulkan, GLFW и Dear ImGui показывает две сферы. Каждая использует общую индексированную сетку из 98 вершин и 192 треугольников, свой uniform-буфер и свой набор дескрипторов.

## Сборка в WSL 2 (Ubuntu 24.04)

Для запуска окна нужен WSLg. В Ubuntu выполните из корня проекта:

```bash
sudo apt update
sudo apt install build-essential cmake ninja-build git libglm-dev libvulkan-dev \
    vulkan-validationlayers glslc mesa-vulkan-drivers \
    libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
command -v glslc
cmake --preset debug -DGLFW_BUILD_WAYLAND=OFF
cmake --build build-debug --parallel
./build-debug/vulkan-starter-app
```

При первой конфигурации CMake загружает зависимости с GitHub. Шейдеры компилируются при сборке.

## Управление

- **Mode** переключает перспективную и ортографическую проекции.
- **Object** выбирает сферу для редактирования. **Position**, **Rotation** и **Scale** задают перенос, углы Эйлера в градусах и масштаб по трём осям. **Tint** умножается на процедурный цвет, вычисляемый из локальных координат вершин.
- **Pause / Play** останавливает и возобновляет движение и вращение первой сферы с текущей фазы. **Reset phase** возвращает фазу к нулю. **Speed**, **Radius** и **Height** регулируют скорость и размер траектории.

Основа проекта — [Vulkan Starter App](https://github.com/vladeemerr/vulkan-starter-app).
