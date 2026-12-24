#include "wlfw-qmi.h"

#include <gtest/gtest.h>

#include <cerrno>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace {

uint16_t msgLen(const qmi_buf& b) {
    uint16_t v;
    std::memcpy(&v, b.data + 5, sizeof(v));
    return v;
}

qmi_buf withResult(std::initializer_list<uint8_t> val) {
    qmi_buf b;
    qmi_init(&b, 2, 1, 0x24);
    std::vector<uint8_t> v(val);
    qmi_put_tlv(&b, 0x02, v.data(), static_cast<uint16_t>(v.size()));
    return b;
}

}  // namespace

TEST(WlfwQmi, BuildsTlvsAndFindsThem) {
    qmi_buf b;
    qmi_init(&b, 0, 7, 0x24);
    ASSERT_EQ(b.len, sizeof(qmi_hdr));
    ASSERT_TRUE(qmi_put_u8(&b, 0x01, 5));
    ASSERT_TRUE(qmi_put_u32(&b, 0x10, 0x11223344u));
    EXPECT_EQ(msgLen(b), b.len - sizeof(qmi_hdr));
    uint16_t len = 0;
    const uint8_t* v = qmi_find_tlv(b.data, b.len, 0x10, &len);
    ASSERT_NE(v, nullptr);
    EXPECT_EQ(len, 4);
    uint32_t got = 0;
    std::memcpy(&got, v, sizeof(got));
    EXPECT_EQ(got, 0x11223344u);
    v = qmi_find_tlv(b.data, b.len, 0x01, &len);
    ASSERT_NE(v, nullptr);
    EXPECT_EQ(len, 1);
    EXPECT_EQ(v[0], 5);
    EXPECT_EQ(qmi_find_tlv(b.data, b.len, 0x55, &len), nullptr);
}

TEST(WlfwQmi, Var16PrefixesTheLength) {
    qmi_buf b;
    qmi_init(&b, 0, 1, 0x29);
    ASSERT_TRUE(qmi_put_var16(&b, 0x13, "abc", 3));
    uint16_t len = 0;
    const uint8_t* v = qmi_find_tlv(b.data, b.len, 0x13, &len);
    ASSERT_NE(v, nullptr);
    EXPECT_EQ(len, 5);
    EXPECT_EQ(v[0], 3);
    EXPECT_EQ(v[1], 0);
    EXPECT_EQ(std::memcmp(v + 2, "abc", 3), 0);
}

TEST(WlfwQmi, RefusesTlvsThatDoNotFit) {
    qmi_buf b;
    qmi_init(&b, 0, 1, 0x29);
    size_t before = b.len;
    std::vector<uint8_t> big(8192, 0);
    EXPECT_FALSE(qmi_put_tlv(&b, 0x01, big.data(), static_cast<uint16_t>(big.size())));
    EXPECT_EQ(b.len, before);
}

TEST(WlfwQmi, FindRejectsTruncatedMessages) {
    uint16_t len = 0;
    const uint8_t truncated[] = {0, 0, 0, 0, 0, 0, 0, 0x02, 0x10, 0x00, 1, 2};
    EXPECT_EQ(qmi_find_tlv(truncated, sizeof(truncated), 0x02, &len), nullptr);
    const uint8_t shortMsg[] = {0, 0, 0};
    EXPECT_EQ(qmi_find_tlv(shortMsg, sizeof(shortMsg), 0x02, &len), nullptr);
}

TEST(WlfwQmi, CheckResult) {
    uint16_t err = 0xffff;
    qmi_buf ok = withResult({0, 0, 0, 0});
    EXPECT_EQ(qmi_check_result(ok.data, ok.len, &err), 0);
    EXPECT_EQ(err, 0);
    qmi_buf fail = withResult({1, 0, 0x30, 0});
    EXPECT_EQ(qmi_check_result(fail.data, fail.len, &err), -EIO);
    EXPECT_EQ(err, 0x30);
    qmi_buf shortTlv = withResult({0, 0});
    EXPECT_EQ(qmi_check_result(shortTlv.data, shortTlv.len, &err), -EPROTO);
    qmi_buf none;
    qmi_init(&none, 2, 1, 0x24);
    EXPECT_EQ(qmi_check_result(none.data, none.len, &err), -EPROTO);
}
