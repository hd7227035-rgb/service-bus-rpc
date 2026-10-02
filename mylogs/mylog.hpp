/*
    全局接口模块实现 简化用户操作
*/

#ifndef __M_MYLOG_H__
#define __M_MYLOG_H__

#include "logger.hpp"

namespace mylog{
    // 1.提供获取指定日志器 默认日治其 以及停止所有日志器和清空缓冲区的全局接口 避免用于自己操作单例对象
    inline Logger::ptr getlogger(const std::string &loggername){
        return mylog::LoggerManager::GetInstance().getlogger(loggername);
    }
    inline Logger::ptr getdefaultlogger(){
        return mylog::LoggerManager::GetInstance().getdefaultlogger();
    }
    inline void shutdown(){
        mylog::LoggerManager::GetInstance().shutdown();
    }

    // 2.使用宏函数对日志器的接口进行代理 代理模式
    #define DEBUG(fmt, ...) DEBUG(__FILE__, __LINE__, fmt, ##__VA_ARGS__)
    #define INFO(fmt, ...) INFO(__FILE__, __LINE__, fmt, ##__VA_ARGS__)
    #define WARNING(fmt, ...) WARNING(__FILE__, __LINE__, fmt, ##__VA_ARGS__)
    #define ERROR(fmt, ...) ERROR(__FILE__, __LINE__, fmt, ##__VA_ARGS__)
    #define FATAL(fmt, ...) FATAL(__FILE__, __LINE__, fmt, ##__VA_ARGS__)

    // 3.提供宏函数 直接通过默认日志器进行日志的标准打印
    #define debug(fmt, ...) mylog::getdefaultlogger()->DEBUG(fmt, ##__VA_ARGS__)
    #define info(fmt, ...) mylog::getdefaultlogger()->INFO(fmt, ##__VA_ARGS__)
    #define warning(fmt, ...) mylog::getdefaultlogger()->WARNING(fmt, ##__VA_ARGS__)
    #define error(fmt, ...) mylog::getdefaultlogger()->ERROR(fmt, ##__VA_ARGS__)
    #define fatal(fmt, ...) mylog::getdefaultlogger()->FATAL(fmt, ##__VA_ARGS__)
}

#endif