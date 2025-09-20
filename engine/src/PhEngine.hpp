#pragma once

namespace Phantom {
class PhEngine {
private:
    PhEngine() = default;
    ~PhEngine() = default;

    PhEngine(const PhEngine&) = delete;
    PhEngine& operator=(const PhEngine&) = delete;
    PhEngine(PhEngine&&) = delete;
    PhEngine& operator=(PhEngine&&) = delete;

public:
    static PhEngine& getInstance() {
        static PhEngine instance;
        return instance;
    }
};
}
