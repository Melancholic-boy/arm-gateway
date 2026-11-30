#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>

#include  <modbus/modbus.h>

struct ModbusDeleter {
    bool connected{false};
    void operator()(modbus_t* ctx) const  noexcept
    {
        if (ctx==nullptr) {
            return;
        }

    if(connected) {
        modbus_close(ctx);
    }
    modbus_free(ctx);//释放资源
    }//仿函数，让该类对象可以像函数一样被调用ModubusDeleter(ctr)
};

using ModbusPtr = std::unique_ptr<modbus_t, ModbusDeleter>;//智能指针，自动释放资源

int main()
{
    ModbusPtr  ctx{
        modbus_new_tcp("127.0.0.1",1502),
        ModbusDeleter{}
    };
        // 检查上下文是否创建成功
    if (!ctx)
    {
        std::cerr << "Failed to create Modbus context\n";

        return EXIT_FAILURE;
    }

    if (modbus_set_slave(ctx.get(), 1) == -1)
    {
        const int err = errno;

        std::cerr << "Set slave failed: "
                  << modbus_strerror(err) << '\n';

        return EXIT_FAILURE;
    }

    if (modbus_set_response_timeout(
            ctx.get(), 1, 0) == -1)
    {
        const int err = errno;

        std::cerr << "Set response timeout failed: "
                  << modbus_strerror(err) << '\n';

        return EXIT_FAILURE;
    }

        // 4. 关闭字节间超时
    if (modbus_set_byte_timeout(
            ctx.get(), 0, 0) == -1)
    {
        const int err = errno;

        std::cerr << "Set byte timeout failed: "
                  << modbus_strerror(err) << '\n';

        return EXIT_FAILURE;
    }

        // 5. 建立 TCP 连接
    if (modbus_connect(ctx.get()) == -1)
    {
        const int err = errno;

        std::cerr << "Connect failed: "
                  << modbus_strerror(err) << '\n';

        return EXIT_FAILURE;
    }

    // 标记连接成功，RAII 负责关闭连接
    ctx.get_deleter().connected = true;

    std::cout << "Connected to Modbus device\n";

        // 6. 读取两个保持寄存器
    uint16_t raw[2]{};

    const int rc = modbus_read_registers(
        ctx.get(),
        0,      // 起始地址
        2,      // 寄存器数量
        raw
    );

    if (rc == -1)
    {
        const int err = errno;

        std::cerr << "Read registers failed: "
                  << modbus_strerror(err) << '\n';

        return EXIT_FAILURE;
    }

    if (rc != 2)
    {
        std::cerr << "Unexpected register count: "
                  << rc << '\n';

        return EXIT_FAILURE;
    }


    // 7. 输出原始数据和换算数据
    std::cout << std::fixed << std::setprecision(1);

    std::cout << "\n========== Modbus Data ==========\n";

    std::cout << "Temperature raw: "
              << raw[0] << '\n';

    std::cout << "Temperature: "
              << raw[0] / 10.0 << " C\n";

    std::cout << "Humidity raw: "
              << raw[1] << '\n';

    std::cout << "Humidity: "
              << raw[1] / 10.0 << " %RH\n";

    std::cout << "=================================\n";

    return EXIT_SUCCESS;
}
