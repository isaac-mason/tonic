#pragma once

#include "clang/Driver/Job.h"

#include <functional>
#include <optional>
#include <string>
#include <utility>

using JobRunner = std::function<int(const clang::driver::Command &job)>;
using JobPrinter = std::function<void(const clang::driver::Command &job)>;

class BuiltinJob final : public clang::driver::Command {
public:
    BuiltinJob(const clang::driver::Command &job, JobRunner run, JobPrinter print = nullptr)
        : Command(job), run(std::move(run)), print(std::move(print)) {}

    void Print(llvm::raw_ostream &stream, const char *terminator, bool quote, clang::driver::CrashReportInfo *crash) const override {
        if (print) {
            print(*this);
        } else {
            Command::Print(stream, terminator, quote, crash);
        }
    }

    int Execute(llvm::ArrayRef<std::optional<llvm::StringRef>>, std::string *, bool *failedToStart) const override {
        if (failedToStart) {
            *failedToStart = false;
        }
        return run(*this);
    }

private:
    JobRunner run;
    JobPrinter print;
};
