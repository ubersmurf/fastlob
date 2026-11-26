#include <gtest/gtest.h>

#include "fastlob/fix_parser.hpp"
#include "fix_tests_util.hpp"

namespace {

// Valid price cases

TEST(ParsePriceTest, ParsesStandardFourDecimals) {
    EXPECT_EQ(fastlob::parse_price("101.2500"), 1'012'500);
    EXPECT_EQ(fastlob::parse_price("0.0001"), 1);
    EXPECT_EQ(fastlob::parse_price("12345.6789"), 123'456'789);
    EXPECT_EQ(fastlob::parse_price("101.12340"), std::nullopt);
}

TEST(ParsePriceTest, ParsesFewerThanFourDecimalsWithRightPadding) {
    EXPECT_EQ(fastlob::parse_price("101.25"), 1'012'500);
    EXPECT_EQ(fastlob::parse_price("101.2"), 1'012'000);
    EXPECT_EQ(fastlob::parse_price("0.5"), 5'000);
}

TEST(ParsePriceTest, ParsesIntegerWithoutDecimalPoint) {
    EXPECT_EQ(fastlob::parse_price("101"), 1'010'000);
    EXPECT_EQ(fastlob::parse_price("1"), 10'000);
}

// Unvalid situations needs to be refused

TEST(ParsePriceTest, RejectsMoreThanFourDecimalPlaces) {
    EXPECT_EQ(fastlob::parse_price("101.12345"), std::nullopt);
    EXPECT_EQ(fastlob::parse_price("101.123456"), std::nullopt);
}

TEST(ParsePriceTest, RejectsZeroOrNegativePrices) {
    EXPECT_EQ(fastlob::parse_price("-5"), std::nullopt);
    EXPECT_EQ(fastlob::parse_price("-101.25"), std::nullopt);
    EXPECT_EQ(fastlob::parse_price("0"), std::nullopt);
    EXPECT_EQ(fastlob::parse_price("0.0000"), std::nullopt);
}

TEST(ParsePriceTest, RejectsMalformedDecimalSyntax) {
    EXPECT_EQ(fastlob::parse_price(".5"), std::nullopt);     // no numbers before decimal point
    EXPECT_EQ(fastlob::parse_price("101."), std::nullopt);   // no numbers after decimal point
    EXPECT_EQ(fastlob::parse_price("10.1.2"), std::nullopt); // double decimal point
    EXPECT_EQ(fastlob::parse_price(""), std::nullopt);       // empty string
    EXPECT_EQ(fastlob::parse_price("101.2a"), std::nullopt); // unvalid character
    EXPECT_EQ(fastlob::parse_price(" 101.2"), std::nullopt); // space
}

TEST(ParsePriceTest, RejectsIntegerOverflow) {
    EXPECT_EQ(fastlob::parse_price("9999999999999999"), std::nullopt); // overflow
}

// Framing, Bodylength, checksum tests

TEST(FramingAndChecksumTest, RejectsEmptyOrTruncatedHeader) {
    EXPECT_EQ(fastlob::parse_fix_message("").error, fastlob::ParseError::TruncatedBuffer);
    EXPECT_EQ(fastlob::parse_fix_message("8=FIX.4.2\x01" "9=").error, fastlob::ParseError::TruncatedBuffer);
    EXPECT_EQ(fastlob::parse_fix_message("8=FIX.4.2\x01" "9=12").error, fastlob::ParseError::TruncatedBuffer);
}

TEST(FramingAndChecksumTest, RejectsInvalidHeaderOrderOrProtocol) {
    // messages starting without 8=FIX.4.2 
    EXPECT_EQ(fastlob::parse_fix_message("9=10\x01" "8=FIX.4.2\x01").error, fastlob::ParseError::InvalidHeader);
    // wrong protocol version
    EXPECT_EQ(fastlob::parse_fix_message("8=FIX.4.4\x01" "9=10\x01" "35=D\x01" "10=000\x01").error, fastlob::ParseError::InvalidHeader);
    // no 9= after 8=FIX.4.2
    EXPECT_EQ(fastlob::parse_fix_message("8=FIX.4.2\x01" "35=D\x01" "9=10\x01").error, fastlob::ParseError::InvalidHeader);
    // 9= value is not a number or non positive
    EXPECT_EQ(fastlob::parse_fix_message("8=FIX.4.2\x01" "9=abc\x01" "10=000\x01").error, fastlob::ParseError::InvalidHeader);
    EXPECT_EQ(fastlob::parse_fix_message("8=FIX.4.2\x01" "9=0\x01" "10=000\x01").error, fastlob::ParseError::InvalidHeader);
}

TEST(FramingAndChecksumTest, RejectsTruncatedBodyOrTrailer) {
    std::string valid = make_fix("35=D\x01" "11=ORD1\x01" "55=AAPL\x01" "54=1\x01" "38=100\x01" "40=2\x01" "44=150.25\x01");
    // trailer missing
    std::string_view truncated_trailer(valid.data(), valid.size() - 3);
    EXPECT_EQ(fastlob::parse_fix_message(truncated_trailer).error, fastlob::ParseError::TruncatedBuffer);

    // truncated body
    std::string_view truncated_body(valid.data(), 25);
    EXPECT_EQ(fastlob::parse_fix_message(truncated_body).error, fastlob::ParseError::TruncatedBuffer);
}

TEST(FramingAndChecksumTest, RejectsBodyLengthMismatch) {
    std::string raw = "8=FIX.4.2\x01" "9=10\x01" "35=D\x01" "99=1\x01" "10=123\x01";
    std::string bad_len = "8=FIX.4.2\x01" "9=4\x01" "35=D\x01" "10=181\x01";
    EXPECT_EQ(fastlob::parse_fix_message(bad_len).error, fastlob::ParseError::BodyLengthMismatch);
}

TEST(FramingAndChecksumTest, RejectsChecksumMismatch) {
    std::string valid = make_fix("35=D\x01" "11=ORD1\x01" "55=AAPL\x01" "54=1\x01" "38=100\x01" "40=2\x01" "44=150.25\x01");
    // manipulate the checksum
    char& last_digit = valid[valid.size() - 2];
    last_digit = (last_digit == '9') ? '0' : static_cast<char>(last_digit + 1);

    EXPECT_EQ(fastlob::parse_fix_message(valid).error, fastlob::ParseError::ChecksumMismatch);
}

TEST(FramingAndChecksumTest, PassesFramingAndChecksumForValidFrame) {
    // unknown msg type
    std::string valid_unknown_type = make_fix("35=Z\x01");
    EXPECT_EQ(fastlob::parse_fix_message(valid_unknown_type).error, fastlob::ParseError::UnknownMsgType);
}

// Field tokenization and essential field validation tests

TEST(FieldTokenizationTest, RejectsMalformedTagValuePairs) {
    // without '=' character
    std::string no_equals = make_fix("35=D\x01" "INVALID_FIELD\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_equals).error, fastlob::ParseError::MalformedField);

    // Tag ID is not a figure
    std::string non_numeric_tag = make_fix("35=D\x01" "ABC=123\x01");
    EXPECT_EQ(fastlob::parse_fix_message(non_numeric_tag).error, fastlob::ParseError::InvalidNumberFormat);

    // Tag value is empty ("55=\x01")
    std::string empty_value = make_fix("35=D\x01" "55=\x01");
    const auto res = fastlob::parse_fix_message(empty_value);
    EXPECT_EQ(res.error, fastlob::ParseError::MalformedField);
    EXPECT_EQ(res.error_tag, 55U);
}

TEST(FieldTokenizationTest, RejectsWhenMsgTypeIsNotFirstBodyTag) {
    std::string not_first_35 = make_fix("49=SENDER\x01" "35=D\x01" "56=TARGET\x01");
    const auto res = fastlob::parse_fix_message(not_first_35);
    EXPECT_EQ(res.error, fastlob::ParseError::InvalidHeader);
    EXPECT_EQ(res.error_tag, 49U);
}

TEST(FieldTokenizationTest, RejectsDuplicateTags) {
    std::string dup_cl_ord = make_fix("35=D\x01" "11=A\x01" "11=B\x01" "55=AAPL\x01" "54=1\x01" "38=10\x01" "40=2\x01" "44=100\x01");
    const auto res = fastlob::parse_fix_message(dup_cl_ord);
    EXPECT_EQ(res.error, fastlob::ParseError::InvalidFieldValue);
    EXPECT_EQ(res.error_tag, 11U);
}

TEST(FieldTokenizationTest, RejectsInvalidEnumCharacters) {
    std::string bad_side = make_fix("35=D\x01" "11=O1\x01" "55=AAPL\x01" "54=9\x01" "38=10\x01" "40=2\x01" "44=100\x01");
    const auto side_res = fastlob::parse_fix_message(bad_side);
    EXPECT_EQ(side_res.error, fastlob::ParseError::InvalidFieldValue);
    EXPECT_EQ(side_res.error_tag, 54U);

    std::string bad_ord_type = make_fix("35=D\x01" "11=O1\x01" "55=AAPL\x01" "54=1\x01" "38=10\x01" "40=9\x01" "44=100\x01");
    const auto type_res = fastlob::parse_fix_message(bad_ord_type);
    EXPECT_EQ(type_res.error, fastlob::ParseError::InvalidFieldValue);
    EXPECT_EQ(type_res.error_tag, 40U);
}

TEST(FieldTokenizationTest, RejectsMissingOrInvalidMsgType) {
    // Tag 35 not existing
    std::string missing_35 = make_fix("49=SENDER\x01" "56=TARGET\x01" "34=1\x01");
    const auto res = fastlob::parse_fix_message(missing_35);
    EXPECT_EQ(res.error, fastlob::ParseError::InvalidHeader);
    EXPECT_EQ(res.error_tag, 49U);

    // Unsupported multicharacter message type MsgType ("35=AE")
    std::string multi_char_35 = make_fix("35=AE\x01" "49=SENDER\x01");
    EXPECT_EQ(fastlob::parse_fix_message(multi_char_35).error, fastlob::ParseError::UnknownMsgType);
}

TEST(FieldTokenizationTest, RejectsInvalidNumericAndEnumFields) {
    // invalid MsgSeqNum (Tag 34)
    std::string bad_seq = make_fix("35=D\x01" "34=not_a_num\x01");
    EXPECT_EQ(fastlob::parse_fix_message(bad_seq).error, fastlob::ParseError::InvalidNumberFormat);

    // invalid OrderQty (Tag 38 <= 0 or text)
    std::string bad_qty = make_fix("35=D\x01" "11=O1\x01" "55=AAPL\x01" "54=1\x01" "38=0\x01" "40=2\x01" "44=100\x01");
    EXPECT_EQ(fastlob::parse_fix_message(bad_qty).error, fastlob::ParseError::InvalidNumberFormat);

    // invalid Side (except Tag 54: '1' or '2')
    std::string bad_side = make_fix("35=D\x01" "11=O1\x01" "55=AAPL\x01" "54=9\x01" "38=10\x01" "40=2\x01" "44=100\x01");
    EXPECT_EQ(fastlob::parse_fix_message(bad_side).error, fastlob::ParseError::InvalidFieldValue);

    // invalid OrdType (except Tag 40: '1' veya '2' dışında)
    std::string bad_ord_type = make_fix("35=D\x01" "11=O1\x01" "55=AAPL\x01" "54=1\x01" "38=10\x01" "40=9\x01" "44=100\x01");
    const auto type_res = fastlob::parse_fix_message(bad_ord_type);
    EXPECT_EQ(type_res.error, fastlob::ParseError::InvalidFieldValue);
    EXPECT_EQ(type_res.error_tag, 40U);
}

TEST(FieldTokenizationTest, ParsesStandardHeaderFieldsZeroCopy) {
    std::string raw = make_fix(
        "35=D\x01"
        "49=CLIENT_A\x01"
        "56=FASTLOB\x01"
        "34=42\x01"
        "52=20261122-20:30:00.000\x01"
        "11=ORD_1001\x01"
        "55=THYAO\x01"
        "54=1\x01"
        "38=500\x01"
        "40=2\x01"
        "44=312.50\x01"
    );

    const auto res = fastlob::parse_fix_message(raw);
    ASSERT_TRUE(res.ok());
    EXPECT_EQ(res.message.header.begin_string, "FIX.4.2");
    EXPECT_EQ(res.message.header.sender_comp_id, "CLIENT_A");
    EXPECT_EQ(res.message.header.target_comp_id, "FASTLOB");
    EXPECT_EQ(res.message.header.msg_seq_num, 42U);
    EXPECT_EQ(res.message.header.sending_time, "20261122-20:30:00.000");

    // zero copy validation
    EXPECT_GE(res.message.header.sender_comp_id.data(), raw.data());
    EXPECT_LT(res.message.header.sender_comp_id.data(), raw.data() + raw.size());
}

// D : NewOrderSingle end to end tests and essential field tests

TEST(NewOrderSingleTest, RejectsMissingRequiredTags) {
    // Tag 11 (ClOrdID) is missing
    std::string no_11 = make_fix("35=D\x01" "55=AAPL\x01" "54=1\x01" "38=100\x01" "40=2\x01" "44=150.25\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_11).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 55 (Symbol) is missing
    std::string no_55 = make_fix("35=D\x01" "11=ORD1\x01" "54=1\x01" "38=100\x01" "40=2\x01" "44=150.25\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_55).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 54 (Side) is missing
    std::string no_54 = make_fix("35=D\x01" "11=ORD1\x01" "55=AAPL\x01" "38=100\x01" "40=2\x01" "44=150.25\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_54).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 38 (OrderQty) is missing
    std::string no_38 = make_fix("35=D\x01" "11=ORD1\x01" "55=AAPL\x01" "54=1\x01" "40=2\x01" "44=150.25\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_38).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 40 (OrdType) is missing
    std::string no_40 = make_fix("35=D\x01" "11=ORD1\x01" "55=AAPL\x01" "54=1\x01" "38=100\x01" "44=150.25\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_40).error, fastlob::ParseError::MissingRequiredTag);

    // In limit order (40=2) Tag 44 (Price) is missing
    std::string limit_no_44 = make_fix("35=D\x01" "11=ORD1\x01" "55=AAPL\x01" "54=1\x01" "38=100\x01" "40=2\x01");
    EXPECT_EQ(fastlob::parse_fix_message(limit_no_44).error, fastlob::ParseError::MissingRequiredTag);
}

TEST(NewOrderSingleTest, RejectsPriceOnMarketOrder) {
    std::string market_with_px = make_fix(
        "35=D\x01" "11=MKT_BAD\x01" "55=AKBNK\x01" "54=1\x01" "38=100\x01" "40=1\x01" "44=50.00\x01"
    );
    const auto res = fastlob::parse_fix_message(market_with_px);
    EXPECT_EQ(res.error, fastlob::ParseError::InvalidFieldValue);
    EXPECT_EQ(res.error_tag, 44U);
}

TEST(FramingAndChecksumTest, ReturnsExactConsumedBytesWhenBufferHasMultipleMessages) {
    std::string msg1 = make_fix("35=D\x01" "11=O1\x01" "55=AAPL\x01" "54=1\x01" "38=10\x01" "40=2\x01" "44=100\x01");
    std::string msg2 = make_fix("35=F\x01" "41=O1\x01" "11=C1\x01" "55=AAPL\x01" "54=1\x01");
    std::string stream = msg1 + msg2;

    const auto res1 = fastlob::parse_fix_message(stream);
    ASSERT_TRUE(res1.ok());
    EXPECT_EQ(res1.consumed, msg1.size());

    // Kalan dilimi ikinci mesaj olarak parse et
    std::string_view remaining = std::string_view(stream).substr(res1.consumed);
    const auto res2 = fastlob::parse_fix_message(remaining);
    ASSERT_TRUE(res2.ok());
    EXPECT_EQ(res2.consumed, msg2.size());
}

TEST(NewOrderSingleTest, ParsesCompleteLimitOrderEndToEnd) {
    std::string raw = make_fix(
        "35=D\x01"
        "49=TRADER_1\x01"
        "56=FASTLOB\x01"
        "34=105\x01"
        "52=20261123-00:25:00.123\x01"
        "11=CL_ORD_99\x01"
        "55=GARAN\x01"
        "54=2\x01"       // Sell
        "38=2500\x01"    // OrderQty = 2500
        "40=2\x01"       // Limit
        "44=124.75\x01"  // Price = 1,247,500
        "59=3\x01"       // IOC (ImmediateOrCancel)
    );

    const auto res = fastlob::parse_fix_message(raw);
    ASSERT_TRUE(res.ok());

    // Header controls
    EXPECT_EQ(res.message.header.begin_string, "FIX.4.2");
    EXPECT_EQ(res.message.header.sender_comp_id, "TRADER_1");
    EXPECT_EQ(res.message.header.target_comp_id, "FASTLOB");
    EXPECT_EQ(res.message.header.msg_seq_num, 105U);
    EXPECT_EQ(res.message.header.sending_time, "20261123-00:25:00.123");

    // Validate variant type is NewOrderSingle
    ASSERT_TRUE(std::holds_alternative<fastlob::NewOrderSingle>(res.message.body));
    const auto& order = std::get<fastlob::NewOrderSingle>(res.message.body);

    EXPECT_EQ(order.cl_ord_id, "CL_ORD_99");
    EXPECT_EQ(order.symbol, "GARAN");
    EXPECT_EQ(order.side, fastlob::Side::Sell);
    EXPECT_EQ(order.order_qty, 2500);
    EXPECT_EQ(order.ord_type, fastlob::OrdType::Limit);
    EXPECT_EQ(order.price, 1'247'500);
    EXPECT_EQ(order.tif, fastlob::TimeInForce::ImmediateOrCancel);
}

TEST(NewOrderSingleTest, ParsesMarketOrderWithoutPriceAndDefaultsTifToDay) {
    std::string raw = make_fix(
        "35=D\x01"
        "11=MKT_01\x01"
        "55=AKBNK\x01"
        "54=1\x01"       // Buy
        "38=1000\x01"
        "40=1\x01"       // Market (Tag 44 or Tag 59 is missing)
    );

    const auto res = fastlob::parse_fix_message(raw);
    ASSERT_TRUE(res.ok());
    ASSERT_TRUE(std::holds_alternative<fastlob::NewOrderSingle>(res.message.body));

    const auto& order = std::get<fastlob::NewOrderSingle>(res.message.body);
    EXPECT_EQ(order.cl_ord_id, "MKT_01");
    EXPECT_EQ(order.symbol, "AKBNK");
    EXPECT_EQ(order.side, fastlob::Side::Buy);
    EXPECT_EQ(order.order_qty, 1000);
    EXPECT_EQ(order.ord_type, fastlob::OrdType::Market);
    EXPECT_EQ(order.price, 0);
    EXPECT_EQ(order.tif, fastlob::TimeInForce::Day);
}

// reject orderqty overflow
TEST(FieldTokenizationTest, RejectsOrderQtyOverflow) {
    // INT64_MAX (9223372036854775807) kabul edilmeli
    std::string max_qty = make_fix("35=D\x01" "11=O1\x01" "55=AAPL\x01" "54=1\x01" "38=9223372036854775807\x01" "40=2\x01" "44=100\x01");
    EXPECT_TRUE(fastlob::parse_fix_message(max_qty).ok());

    // INT64_MAX + 1 (9223372036854775808) reddedilmeli
    std::string overflow_qty = make_fix("35=D\x01" "11=O1\x01" "55=AAPL\x01" "54=1\x01" "38=9223372036854775808\x01" "40=2\x01" "44=100\x01");
    const auto res = fastlob::parse_fix_message(overflow_qty);
    EXPECT_EQ(res.error, fastlob::ParseError::InvalidNumberFormat);
    EXPECT_EQ(res.error_tag, 38U);
}

// ordtype F and G tests

TEST(OrderCancelRequestTest, RejectsMissingRequiredTags) {
    // Tag 41 (OrigClOrdID) is missing
    std::string no_41 = make_fix("35=F\x01" "11=CXL_1\x01" "55=AAPL\x01" "54=1\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_41).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 11 (ClOrdID) is missing
    std::string no_11 = make_fix("35=F\x01" "41=ORD_1\x01" "55=AAPL\x01" "54=1\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_11).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 55 (Symbol) is missing
    std::string no_55 = make_fix("35=F\x01" "41=ORD_1\x01" "11=CXL_1\x01" "54=1\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_55).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 54 (Side) is missing
    std::string no_54 = make_fix("35=F\x01" "41=ORD_1\x01" "11=CXL_1\x01" "55=AAPL\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_54).error, fastlob::ParseError::MissingRequiredTag);
}

TEST(OrderCancelRequestTest, ParsesCompleteCancelRequestEndToEnd) {
    std::string raw = make_fix(
        "35=F\x01"
        "49=TRADER_1\x01"
        "56=FASTLOB\x01"
        "34=106\x01"
        "41=CL_ORD_99\x01"   // old order id
        "11=CXL_ORD_100\x01" // new cancel order id
        "55=GARAN\x01"
        "54=2\x01"           // sell
    );

    const auto res = fastlob::parse_fix_message(raw);
    ASSERT_TRUE(res.ok());
    ASSERT_TRUE(std::holds_alternative<fastlob::OrderCancelRequest>(res.message.body));

    const auto& cancel = std::get<fastlob::OrderCancelRequest>(res.message.body);
    EXPECT_EQ(cancel.orig_cl_ord_id, "CL_ORD_99");
    EXPECT_EQ(cancel.cl_ord_id, "CXL_ORD_100");
    EXPECT_EQ(cancel.symbol, "GARAN");
    EXPECT_EQ(cancel.side, fastlob::Side::Sell);
}

TEST(OrderCancelReplaceRequestTest, RejectsMissingRequiredTags) {
    // Tag 41 (OrigClOrdID) is missing
    std::string no_41 = make_fix("35=G\x01" "11=RPL_1\x01" "55=THYAO\x01" "54=1\x01" "38=500\x01" "40=2\x01" "44=310.00\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_41).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 11 (ClOrdID) is missing
    std::string no_11 = make_fix("35=G\x01" "41=ORD_1\x01" "55=THYAO\x01" "54=1\x01" "38=500\x01" "40=2\x01" "44=310.00\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_11).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 55 (Symbol) is missing
    std::string no_55 = make_fix("35=G\x01" "41=ORD_1\x01" "11=RPL_1\x01" "54=1\x01" "38=500\x01" "40=2\x01" "44=310.00\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_55).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 54 (Side) is missing
    std::string no_54 = make_fix("35=G\x01" "41=ORD_1\x01" "11=RPL_1\x01" "55=THYAO\x01" "38=500\x01" "40=2\x01" "44=310.00\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_54).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 38 (OrderQty) is missing
    std::string no_38 = make_fix("35=G\x01" "41=ORD_1\x01" "11=RPL_1\x01" "55=THYAO\x01" "54=1\x01" "40=2\x01" "44=310.00\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_38).error, fastlob::ParseError::MissingRequiredTag);

    // Tag 40 (OrdType) is missing
    std::string no_40 = make_fix("35=G\x01" "41=ORD_1\x01" "11=RPL_1\x01" "55=THYAO\x01" "54=1\x01" "38=500\x01" "44=310.00\x01");
    EXPECT_EQ(fastlob::parse_fix_message(no_40).error, fastlob::ParseError::MissingRequiredTag);

    // In limit replace order (40=2) Tag 44 (Price) is missing
    std::string limit_no_44 = make_fix("35=G\x01" "41=ORD_1\x01" "11=RPL_1\x01" "55=THYAO\x01" "54=1\x01" "38=500\x01" "40=2\x01");
    EXPECT_EQ(fastlob::parse_fix_message(limit_no_44).error, fastlob::ParseError::MissingRequiredTag);
}

TEST(OrderCancelReplaceRequestTest, ParsesCompleteReplaceRequestEndToEnd) {
    std::string raw = make_fix(
        "35=G\x01"
        "49=TRADER_1\x01"
        "56=FASTLOB\x01"
        "34=107\x01"
        "41=CL_ORD_99\x01"   // old order id
        "11=RPL_ORD_101\x01" // new order id
        "55=THYAO\x01"
        "54=1\x01"           // buy
        "38=1500\x01"        // new amount
        "40=2\x01"           // limit
        "44=315.40\x01"      // new price
    );

    const auto res = fastlob::parse_fix_message(raw);
    ASSERT_TRUE(res.ok());
    ASSERT_TRUE(std::holds_alternative<fastlob::OrderCancelReplaceRequest>(res.message.body));

    const auto& replace = std::get<fastlob::OrderCancelReplaceRequest>(res.message.body);
    EXPECT_EQ(replace.orig_cl_ord_id, "CL_ORD_99");
    EXPECT_EQ(replace.cl_ord_id, "RPL_ORD_101");
    EXPECT_EQ(replace.symbol, "THYAO");
    EXPECT_EQ(replace.side, fastlob::Side::Buy);
    EXPECT_EQ(replace.order_qty, 1500);
    EXPECT_EQ(replace.ord_type, fastlob::OrdType::Limit);
    EXPECT_EQ(replace.price, 3'154'000);
}

}