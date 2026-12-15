#ifndef BSP_T_PANEL_P4_TOUCH_TYPES_DEFINED
#define BSP_T_PANEL_P4_TOUCH_TYPES_DEFINED


#include <bsp/hardware.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

#if T_PANEL_P4_BSP_IS_STANDARD
#include <pdl/drivers/touch/jadard/jadard.hpp>
#elif T_PANEL_P4_BSP_IS_ROUND
#include <pdl/drivers/touch/gt911/gt911.hpp>
#include <pdl/ports/esp_idf/i2c_device.hpp>
#else
#include <pdl/drivers/touch/ili9882/ili9882.hpp>
#endif

namespace bsp::T_PANEL_P4_BSP_NAMESPACE
{
    namespace detail
    {
#if T_PANEL_P4_BSP_IS_STANDARD
        using NativeTouch = pdl::touch::JadardTouch;
        using NativeTouchData = pdl::touch::JadardTouchData;
#elif T_PANEL_P4_BSP_IS_ROUND
        using NativeTouch = pdl::touch::Gt911Touch;
        using NativeTouchData = pdl::touch::Gt911TouchData;

        // Observe the driver's own product ID read, including IDs it rejects.
        class Gt911Transport final : public pdl::I2cDevice
        {
        public:
            Gt911Transport(pdl::esp_idf::I2cBus &bus, std::uint16_t address, std::uint32_t hz)
                : device_(bus, address, hz) {}

            pdl::Status initialize() override { return device_.initialize(); }
            pdl::Status deinitialize() override { return device_.deinitialize(); }
            pdl::Status write(const std::uint8_t *data, std::size_t size, std::uint32_t timeout_ms) override
            {
                return device_.write(data, size, timeout_ms);
            }
            pdl::Status read(std::uint8_t *data, std::size_t size, std::uint32_t timeout_ms) override
            {
                return device_.read(data, size, timeout_ms);
            }
            pdl::Status writeRead(const std::uint8_t *command, std::size_t command_size,
                                  std::uint8_t *data, std::size_t size, std::uint32_t timeout_ms) override;

        private:
            pdl::esp_idf::I2cDevice device_;
        };
#else
        using NativeTouch = pdl::touch::Ili9882Touch;
        using NativeTouchData = pdl::touch::Ili9882TouchData;
#endif
    }

    struct TouchPoint
    {
        std::uint16_t x{};
        std::uint16_t y{};
        std::uint16_t strength{};
        std::uint8_t track_id{};
    };

    struct TouchData
    {
        static constexpr std::size_t maximumPoints = 10;
        std::uint8_t finger_count{};
        bool edge_touch{};
        std::array<TouchPoint, maximumPoints> points{};
    };

    // Common borrowed controller API. Board owns initialization and teardown.
    class TouchController
    {
        static_assert(detail::NativeTouchData::maximumPoints <= TouchData::maximumPoints);

    public:
        static constexpr auto defaultI2cAddress = detail::NativeTouch::defaultI2cAddress;
        static constexpr auto defaultI2cFrequencyHz = detail::NativeTouch::defaultI2cFrequencyHz;

        explicit TouchController(pdl::I2cDevice &device) noexcept : native_(device) {}
        TouchController(const TouchController &) = delete;
        TouchController &operator=(const TouchController &) = delete;

        [[nodiscard]] static constexpr bool isValidI2cAddress(std::uint16_t address) noexcept
        {
#if T_PANEL_P4_BSP_IS_ROUND
            return address == defaultI2cAddress ||
                   address == pdl::touch::Gt911Touch::alternateI2cAddress;
#else
            return address == defaultI2cAddress;
#endif
        }

        [[nodiscard]] bool isInitialized() const noexcept { return native_.isInitialized(); }

        // busy means no new report: keep the previous input state. Only an ok
        // report with zero fingers means release. Errors leave data unchanged.
        [[nodiscard]] pdl::Status readTouchData(TouchData &data,
                                              std::uint32_t timeout_ms = 100) const
        {
            detail::NativeTouchData report{};
            const auto status = native_.readTouchData(report, timeout_ms);
            if (pdl::isError(status))
                return status;
            if (report.finger_count > report.points.size())
                return pdl::Status::invalid_data;
            TouchData result{};
            result.finger_count = report.finger_count;
#if T_PANEL_P4_BSP_IS_STANDARD
            result.edge_touch = report.edge_touch;
#endif
            for (std::size_t index = 0; index < report.finger_count; ++index)
            {
                const auto &point = report.points[index];
                result.points[index] = {point.x, point.y, point.strength,
#if T_PANEL_P4_BSP_IS_ROUND
                                        point.track_id
#else
                                        static_cast<std::uint8_t>(index)
#endif
                };
            }
            data = result;
            return pdl::Status::ok;
        }

        // Escape hatch for chip-specific diagnostics and power modes only.
        [[nodiscard]] detail::NativeTouch &native() noexcept { return native_; }

    private:
        friend class Board;
        [[nodiscard]] pdl::Status initialize(bool software_reset)
        {
#if T_PANEL_P4_BSP_IS_ROUND
            if (software_reset)
                return pdl::Status::unsupported;
            return native_.initialize();
#else
            return native_.initialize(software_reset);
#endif
        }
        [[nodiscard]] pdl::Status deinitialize() { return native_.deinitialize(); }
        detail::NativeTouch native_;
    };
}

namespace bsp
{
    using TouchController = T_PANEL_P4_BSP_NAMESPACE::TouchController;
    using TouchPoint = T_PANEL_P4_BSP_NAMESPACE::TouchPoint;
    using TouchData = T_PANEL_P4_BSP_NAMESPACE::TouchData;
}

#endif // BSP_T_PANEL_P4_TOUCH_TYPES_DEFINED

#if defined(BSP_BOARD_API_PUBLIC)

// 3.5 触摸与中断 API：src/touch.cpp
// ========================================================================
[[nodiscard]] esp_err_t initializeTouch();
[[nodiscard]] esp_err_t initializeTouch(const TouchConfig &config);
[[nodiscard]] esp_err_t deinitializeTouch();
[[nodiscard]] bool isTouchInitialized() const noexcept;
[[nodiscard]] TouchConfig touchConfig() const noexcept;
[[nodiscard]] esp_err_t initializeTouchInterrupt(
    pdl::esp_idf::GpioInterrupt::IsrHandler handler, void *argument = nullptr,
    gpio_int_type_t trigger = GPIO_INTR_NEGEDGE);
[[nodiscard]] esp_err_t deinitializeTouchInterrupt();

// ========================================================================
// 3.13 触摸控制器句柄：src/touch.cpp
// ========================================================================
[[nodiscard]] TouchController *touchController() noexcept;

#elif defined(BSP_BOARD_API_PRIVATE)

// 4.4 触摸驱动与 ISR 转发：src/touch.cpp；复位时序见 src/board.cpp
        // ========================================================================
        [[nodiscard]] esp_err_t initializeTouchOnce(const TouchConfig &config);
#if T_PANEL_P4_BSP_IS_ROUND
        std::optional<detail::Gt911Transport> touch_transport_;
#else
        std::optional<pdl::esp_idf::I2cDevice> touch_transport_;
#endif
        std::optional<TouchController> touch_;
        TouchConfig touch_config_{};
        static void touchInterruptHandler(void *argument);
        std::atomic<pdl::esp_idf::GpioInterrupt::IsrHandler> touch_interrupt_handler_{nullptr};
        std::atomic<void *> touch_interrupt_argument_{nullptr};
        pdl::esp_idf::GpioInterrupt touch_interrupt_;

#endif
