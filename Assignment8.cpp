/*
 * ============================================================================
 * Program Name:   EECS 348 Assignment 8 - University MySQL Database Manager
 * Description:    Object-oriented C++ program using MySQL Connector/C++ that
 *                 drops and recreates five relational tables (Course7,
 *                 Faculty7, Student7, Offering7, and Enrollment7) with
 *                 referential integrity constraints, populates them with the
 *                 provided university dataset, and executes 12 SQL queries
 *                 formatted as ASCII tables.
 * 
 * Edit:           Implemented a Facade class to encapsulate MySQL connection and command execution,
 * 
 * Inputs:         SQL Server credentials (host, user, password, database) and the directory containing the CSV files.
 * Outputs:        Formatted console output displaying each query number, the
 *                 query description, the executed SQL command, and the resulting
 *                 data in a tabular format.    
 * Collaborators:  Jagannath Sritinath Nair, Kaden Shepherd
 * Other Sources:  1. Gemini (https://gemini.google.com) - used as the first
 *                    GenAI comparison model during evaluation.
 *                 2. Copilot(VSCode Integration) - used as the second GenAI comparison model during evaluation.
 *                 3. Claude: Used as initial AI model for creation of classes in assignment 7
 * Author:         Jagannath Sritinath Nair 
 * Edited by:      Kaden Shepherd
 * Creation Date:  December 1, 2026 
 * Edited:         December 10th, 2026
 * ============================================================================
 */
#ifndef ASSIGNMENT7_CSV_TESTS_ONLY // Omit MySQL dependencies when building the CSV-only test executable.
#include <mysql_driver.h>
#include <mysql_connection.h>
#include <cppconn/exception.h>
#include <cppconn/resultset.h>
#include <cppconn/resultset_metadata.h>
#include <cppconn/statement.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <istream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef ASSIGNMENT7_CSV_TESTS_ONLY
class Facade { // Owns the connection and exposes only the requested SQL command method.
public:
    // Connect once and retain the selected database for all subsequent commands.
    Facade(const std::string& host, const std::string& user,
           const std::string& password, const std::string& database) {
        sql::mysql::MySQL_Driver* driver = sql::mysql::get_mysql_driver_instance(); // Get Connector/C++'s shared driver.
        connection_.reset(driver->connect(host, user, password)); // Own the new server connection with RAII.
        connection_->setSchema(database); // Select the explicitly configured database.
    }

    // Execute any SQL command and print a table only when it returns rows.
    void sqlCommand(std::string command) {
        std::unique_ptr<sql::Statement> statement(connection_->createStatement()); // Keep the statement scoped to this call.
        if (statement->execute(command)) { // A true result means the command produced rows.
            std::unique_ptr<sql::ResultSet> results(statement->getResultSet()); // Own the returned result set.
            if (!results) {
                throw std::runtime_error("SQL command returned no result set.");
            }
            printResults(*results); // Display SELECT output before the statement is destroyed.
        }
    }

private:
    std::unique_ptr<sql::Connection> connection_;

    // Buffer each result so column widths can account for every returned value.
    static void printResults(sql::ResultSet& results) {
        sql::ResultSetMetaData* metadata = results.getMetaData(); // Read labels and column count from the server.
        const unsigned int columnCount = metadata->getColumnCount(); // Connector result-set columns use one-based indices.
        std::vector<std::string> headers;
        std::vector<size_t> widths;
        std::vector<std::vector<std::string>> rows;

        for (unsigned int column = 1; column <= columnCount; ++column) { // Initialize headers and minimum widths.
            headers.push_back(metadata->getColumnLabel(column)); // Preserve SQL aliases as displayed headers.
            widths.push_back(headers.back().size()); // Start each width at least as wide as its header.
        }

        while (results.next()) { // Read rows and expand widths as necessary.
            std::vector<std::string> row;
            for (unsigned int column = 1; column <= columnCount; ++column) { // Convert each SQL cell to display text.
                const std::string value = results.isNull(column)
                    ? "NULL" // Make SQL NULL visible instead of printing an empty cell.
                    : std::string(results.getString(column));
                widths[column - 1] = std::max(widths[column - 1], value.size()); // Size the table to its widest cell.
                row.push_back(value); // Buffer rows so widths are known before printing.
            }
            rows.push_back(row);
        }

        printSeparator(widths);
        printRow(headers, widths);
        printSeparator(widths);
        for (const auto& row : rows) { // Print all buffered rows using the measured widths.
            printRow(row, widths);
        }
        printSeparator(widths);
        std::cout << rows.size() << " row(s)\n\n"; // Include a useful count even when a query returns no rows.
    }

    // Draw one horizontal border using the computed width of every column.
    static void printSeparator(const std::vector<size_t>& widths) {
        std::cout << '+';
        for (size_t width : widths) { // Add one padded segment per column.
            std::cout << std::string(width + 2, '-') << '+';
        }
        std::cout << '\n';
    }

    // Print one header or result row aligned with its matching separator.
    static void printRow(const std::vector<std::string>& row,
                         const std::vector<size_t>& widths) {
        std::cout << '|';
        for (size_t column = 0; column < row.size(); ++column) { // Pad each cell to its calculated width.
            std::cout << ' ' << std::left
                      << std::setw(static_cast<int>(widths[column]))
                      << row[column] << " |";
        }
        std::cout << '\n';
    }
};
#endif

namespace csv_import { // CSV parsing and SQL-value conversion are kept independent of Connector/C++.

struct Field {
    std::string value; // Store field contents without CSV quote escaping.
    bool quoted; // Distinguish an intentional quoted empty string from an unquoted NULL marker.
};

enum class ColumnType { // Defines how each source field must be represented in SQL.
    Text,
    Integer,
    Decimal,
    Date
};

struct Column {
    std::string name; // Fixed database column name; never taken from an untrusted CSV value.
    ColumnType type; // Controls numeric validation versus text encoding.
};

// Normalize ASCII header text without passing signed chars to cctype.
static std::string lowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

// Trim only where syntax requires normalization; stored text values stay untouched.
static std::string trimAscii(const std::string& value) {
    size_t first = 0;
    while (first < value.size() &&
           std::isspace(static_cast<unsigned char>(value[first])) != 0) {
        ++first;
    }
    size_t last = value.size();
    // Find the end of the value before any trailing whitespace.
    while (last > first &&
           std::isspace(static_cast<unsigned char>(value[last - 1])) != 0) {
        --last;
    }
    return value.substr(first, last - first);
}

// Attach the source path and physical line to every CSV validation error.
static std::runtime_error csvError(const std::string& source, size_t line,
                                   const std::string& message) {
    return std::runtime_error(source + ":" + std::to_string(line) + ": " + message);
}

// Read one logical CSV record, allowing quoted fields to span physical lines.
static bool readRecord(std::istream& input, std::vector<Field>& fields,
                       size_t& physicalLine, size_t& recordStartLine,
                       const std::string& source) {
    enum class State { // State machine supports commas, doubled quotes, and embedded newlines.
        FieldStart,
        Unquoted,
        Quoted,
        AfterQuote
    };

    fields.clear();
    recordStartLine = physicalLine; // Retain the first physical line for useful diagnostics.
    State state = State::FieldStart;
    Field field{"", false};
    bool consumedInput = false; // Distinguish clean EOF from a final unterminated record.

    while (true) { // Consume characters until a record ends or malformed input is found.
        const int next = input.get();
        if (next == std::char_traits<char>::eof()) {
            if (input.bad()) {
                throw csvError(source, physicalLine, "error reading CSV input.");
            }
            if (state == State::Quoted) { // EOF inside quotes means the record is malformed.
                throw csvError(source, recordStartLine, "unterminated quoted field.");
            }
            if (!consumedInput && fields.empty() && state == State::FieldStart) { // No bytes means normal EOF.
                return false;
            }
            fields.push_back(field);
            return true;
        }

        consumedInput = true;
        const char ch = static_cast<char>(next);
        if (ch == '\r' || ch == '\n') { // Normalize line endings and distinguish embedded from record newlines.
            if (ch == '\r' && input.peek() == '\n') { // Treat CRLF as one physical line ending.
                input.get();
            }
            if (state == State::Quoted) { // Newlines inside quotes belong to the field, not the record boundary.
                field.value += '\n';
                ++physicalLine;
                continue;
            }
            ++physicalLine;
            fields.push_back(field);
            return true;
        }

        switch (state) { // Apply CSV syntax according to the current field state.
        case State::FieldStart:
            // Start quoting only at the beginning of a field; otherwise append plain data.
            if (ch == '"') {
                field.quoted = true; // Only a quote at the start of a field opens quoted mode.
                state = State::Quoted;
            } else if (ch == ',') {
                fields.push_back(field);
                field = Field{"", false};
            } else {
                field.value += ch;
                state = State::Unquoted;
            }
            break;
        case State::Unquoted:
            // Quotes cannot begin partway through an unquoted field.
            if (ch == '"') {
                throw csvError(source, physicalLine,
                               "quote found inside an unquoted field.");
            }
            if (ch == ',') {
                fields.push_back(field);
                field = Field{"", false};
                state = State::FieldStart;
            } else {
                field.value += ch;
            }
            break;
        case State::Quoted:
            // A doubled quote is data; a lone quote closes the quoted field.
            if (ch == '"') {
                if (input.peek() == '"') { // RFC-style doubled quotes represent one literal quote.
                    input.get();
                    field.value += '"';
                } else {
                    state = State::AfterQuote;
                }
            } else {
                field.value += ch;
            }
            break;
        case State::AfterQuote:
            // After a closing quote, allow a delimiter or ignorable horizontal spacing only.
            if (ch == ',') {
                fields.push_back(field);
                field = Field{"", false};
                state = State::FieldStart;
            } else if (ch != ' ' && ch != '\t') { // Reject non-whitespace characters after a closing quote.
                throw csvError(source, physicalLine,
                               "unexpected character after a quoted field.");
            }
            break;
        }
    }
}

// Recognize optional headers and reject misspelled or reordered columns.
static bool isHeader(const std::vector<Field>& fields,
                     const std::vector<Column>& columns,
                     const std::string& source, size_t line) {
    bool containsColumnName = false; // Header-like rows must be validated, not imported as data.
    for (const Field& field : fields) { // Check whether this row resembles a header.
        const std::string candidate = lowerAscii(trimAscii(field.value));
        for (const Column& column : columns) { // Compare against the fixed schema labels.
            if (candidate == lowerAscii(column.name)) {
                containsColumnName = true;
                break;
            }
        }
        if (containsColumnName) {
            break;
        }
    }
    if (!containsColumnName) { // A row with no known column labels is treated as headerless data.
        return false;
    }
    if (fields.size() != columns.size()) {
        throw csvError(source, line, "CSV header has the wrong number of columns.");
    }
    for (size_t i = 0; i < columns.size(); ++i) { // Require every header cell in the expected position.
        if (lowerAscii(trimAscii(fields[i].value)) != lowerAscii(columns[i].name)) {
            throw csvError(source, line,
                "CSV header must match the expected column names and order.");
        }
    }
    return true;
}

// Unquoted empty, NULL, or \N means SQL NULL; quoted forms are literal text.
static bool isNullValue(const Field& field) {
    // Quoting explicitly makes even empty or NULL-looking content literal data.
    if (field.quoted) {
        return false;
    }
    const std::string value = trimAscii(field.value);
    return field.value.empty() || lowerAscii(value) == "null" || value == "\\N"; // Unquoted blank and NULL markers are SQL NULL.
}

// Permit only a numeric token appropriate for the declared SQL type.
static std::string numericLiteral(const Field& field, ColumnType type,
                                  const std::string& source, size_t line) {
    const std::string value = trimAscii(field.value);
    size_t position = 0;
    if (position < value.size() && (value[position] == '+' || value[position] == '-')) { // Accept one leading sign.
        ++position;
    }

    bool hasDigit = false; // Reject signs or decimal points without any digits.
    bool hasDecimalPoint = false; // Integers may not contain a decimal point.
    for (; position < value.size(); ++position) { // Reject SQL syntax and nonnumeric characters.
        const char ch = value[position];
        if (ch >= '0' && ch <= '9') {
            hasDigit = true;
        } else if (ch == '.' && type == ColumnType::Decimal && !hasDecimalPoint) {
            hasDecimalPoint = true;
        } else {
            throw csvError(source, line, "invalid numeric value.");
        }
    }
    if (!hasDigit) {
        throw csvError(source, line, "invalid numeric value.");
    }
    return value;
}

static unsigned int datePart(const std::string& value,
                             const std::string& source, size_t line) {
    if (value.empty()) {
        throw csvError(source, line, "invalid date value.");
    }

    unsigned int result = 0;
    for (unsigned char ch : value) {
        if (ch < '0' || ch > '9') {
            throw csvError(source, line, "invalid date value.");
        }
        result = result * 10 + static_cast<unsigned int>(ch - '0');
    }
    return result;
}

static std::string normalizedDate(const Field& field,
                                  const std::string& source, size_t line) {
    const std::string value = trimAscii(field.value);
    unsigned int year = 0;
    unsigned int month = 0;
    unsigned int day = 0;

    if (value.size() == 10 && value[4] == '-' && value[7] == '-') {
        year = datePart(value.substr(0, 4), source, line);
        month = datePart(value.substr(5, 2), source, line);
        day = datePart(value.substr(8, 2), source, line);
    } else {
        const size_t firstSlash = value.find('/');
        const size_t secondSlash = firstSlash == std::string::npos
            ? std::string::npos : value.find('/', firstSlash + 1);
        if (firstSlash == std::string::npos ||
            secondSlash == std::string::npos ||
            value.find('/', secondSlash + 1) != std::string::npos ||
            firstSlash > 2 || secondSlash - firstSlash - 1 > 2 ||
            value.size() - secondSlash - 1 != 4) {
            throw csvError(source, line, "invalid date value.");
        }
        month = datePart(value.substr(0, firstSlash), source, line);
        day = datePart(value.substr(firstSlash + 1, secondSlash - firstSlash - 1),
                       source, line);
        year = datePart(value.substr(secondSlash + 1), source, line);
    }

    if (year < 1000 || year > 9999 || month < 1 || month > 12 || day < 1) {
        throw csvError(source, line, "invalid date value.");
    }

    static const unsigned int daysPerMonth[] =
        {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    unsigned int maxDay = daysPerMonth[month - 1];
    const bool isLeapYear = year % 400 == 0 ||
        (year % 4 == 0 && year % 100 != 0);
    if (month == 2 && isLeapYear) {
        ++maxDay;
    }
    if (day > maxDay) {
        throw csvError(source, line, "invalid date value.");
    }

    std::ostringstream normalized;
    normalized << std::setfill('0') << std::setw(4) << year << '-'
               << std::setw(2) << month << '-'
               << std::setw(2) << day;
    return normalized.str();
}

// Encode text as hex so apostrophes/backslashes are independent of SQL mode.
static std::string sqlLiteral(const Field& field, ColumnType type,
                              const std::string& source, size_t line) {
    // Unquoted blank, NULL, and \N represent SQL NULL; quoted values stay literal.
    if (isNullValue(field)) {
        return "NULL";
    }
    if (type == ColumnType::Integer || type == ColumnType::Decimal) { // Only validated numeric characters enter SQL unquoted.
        return numericLiteral(field, type, source, line);
    }

    static const char hex[] = "0123456789ABCDEF";
    std::string literal = "CONVERT(X'"; // Hex encoding avoids SQL-mode-sensitive quote/backslash escaping.
    const std::string value = type == ColumnType::Date
        ? normalizedDate(field, source, line)
        : (field.quoted ? field.value : trimAscii(field.value));
    literal.reserve(23 + value.size() * 2);
    for (unsigned char ch : value) { // Emit each original byte as two hex digits.
        literal += hex[ch >> 4];
        literal += hex[ch & 0x0F];
    }
    literal += "' USING utf8mb4)";
    return literal;
}

// Map a validated CSV row to an INSERT value tuple in schema column order.
static std::string sqlTuple(const std::vector<Field>& fields,
                            const std::vector<Column>& columns,
                            const std::string& source, size_t line) {
    if (fields.size() != columns.size()) { // Fail before mapping values to the wrong database columns.
        throw csvError(source, line, "row has the wrong number of columns.");
    }

    std::string tuple = "(";
    for (size_t i = 0; i < fields.size(); ++i) { // Use the corresponding column's declared type.
        if (i != 0) {
            tuple += ", ";
        }
        tuple += sqlLiteral(fields[i], columns[i].type, source, line);
    }
    tuple += ")";
    return tuple;
}

} // namespace csv_import

#ifndef ASSIGNMENT7_CSV_TESTS_ONLY
// Join platform-appropriate path separators for the five input CSV files.
static std::string joinPath(const std::string& directory,
                            const std::string& filename) {
    if (directory.empty()) { // An empty directory means the current working directory.
        return filename;
    }
    const char last = directory.back();
    if (last == '/' || last == '\\') { // Avoid adding a duplicate separator.
        return directory + filename;
    }
#ifdef _WIN32
    return directory + "\\" + filename;
#else
    return directory + "/" + filename;
#endif
}

// Send one bounded batch and retain source-line context if MySQL rejects it.
static void flushCsvBatch(Facade& database, const std::string& path,
                          const std::string& table,
                          const std::string& columnList,
                          std::vector<std::string>& batch,
                          size_t firstLine, size_t lastLine) {
    if (batch.empty()) { // Nothing to send when the final batch is empty.
        return;
    }

    std::string command = "INSERT INTO " + table + " (" + columnList + ") VALUES "; // Send a bounded multi-row insert.
    for (size_t i = 0; i < batch.size(); ++i) { // Join tuples into one INSERT statement.
        if (i != 0) {
            command += ", ";
        }
        command += batch[i];
    }
    try { // Add file and row-range context to database errors.
        database.sqlCommand(command);
    } catch (const std::exception& error) {
        // Report the source-line range because a batch can contain several CSV records.
        throw std::runtime_error(path + ":" + std::to_string(firstLine) + "-" +
            std::to_string(lastLine) + ": insert failed: " + error.what());
    }
    batch.clear();
}

// Validate and batch-import one CSV file using only fixed table/column metadata.
static size_t loadCsv(Facade& database, const std::string& directory,
                      const std::string& filename, const std::string& table,
                      const std::vector<csv_import::Column>& columns) {
    const std::string path = joinPath(directory, filename);
    std::ifstream input(path.c_str(), std::ios::binary);
    if (!input) { // Fail before creating any SQL command if the file is absent.
        throw std::runtime_error("Unable to open CSV file: " + path);
    }

    char signature[3] = {}; // Detect and skip an optional UTF-8 byte-order mark.
    input.read(signature, sizeof(signature));
    const bool hasUtf8Bom = input.gcount() == 3 &&
        static_cast<unsigned char>(signature[0]) == 0xEF &&
        static_cast<unsigned char>(signature[1]) == 0xBB &&
        static_cast<unsigned char>(signature[2]) == 0xBF;
    if (!hasUtf8Bom) { // Rewind ordinary UTF-8/ASCII files after the signature check.
        input.clear();
        input.seekg(0);
    }
    if (!input) { // Do not continue after a failed seek or file read.
        throw std::runtime_error("Unable to read CSV file: " + path);
    }

    std::string columnList;
    for (size_t i = 0; i < columns.size(); ++i) { // Build the INSERT list from trusted schema names.
        if (i != 0) {
            columnList += ", ";
        }
        columnList += columns[i].name;
    }

    const size_t batchSize = 250; // Limit SQL command size while reducing network round trips.
    std::vector<std::string> batch;
    batch.reserve(batchSize);
    size_t batchStartLine = 0;
    size_t batchEndLine = 0;
    size_t physicalLine = 1;
    size_t recordStartLine = 1;
    size_t dataRows = 0;
    bool firstRecord = true; // Only the first nonblank record can be a header.
    std::vector<csv_import::Field> fields;

    while (csv_import::readRecord(input, fields, physicalLine,
                                  recordStartLine, path)) {
        if (fields.size() == 1 && fields[0].value.empty() && !fields[0].quoted) { // Ignore blank physical lines.
            continue;
        }

        if (firstRecord) { // Validate and skip an optional header before importing data.
            firstRecord = false;
            if (csv_import::isHeader(fields, columns, path, recordStartLine)) { // Skip only a fully validated header.
                continue;
            }
        }

        if (fields.size() != columns.size()) { // Never silently truncate or shift CSV values.
            throw std::runtime_error(path + ":" + std::to_string(recordStartLine) +
                ": expected " + std::to_string(columns.size()) + " fields, found " +
                std::to_string(fields.size()) + ".");
        }

        const std::string values = csv_import::sqlTuple(
            fields, columns, path, recordStartLine);
        if (batch.empty()) { // Track the first source row represented in this batch.
            batchStartLine = recordStartLine;
        }
        batchEndLine = recordStartLine;
        batch.push_back(values);
        ++dataRows;

        if (batch.size() == batchSize) { // Flush at the configured row limit.
            flushCsvBatch(database, path, table, columnList, batch,
                          batchStartLine, batchEndLine);
        }
    }

    if (dataRows == 0) { // Empty or header-only files are likely an incomplete assignment input.
        throw std::runtime_error(path + ": no data rows were found.");
    }
    if (!batch.empty()) {
        flushCsvBatch(database, path, table, columnList, batch,
                      batchStartLine, batchEndLine);
    }
    return dataRows;
}

// Show CSV row totals alongside the corresponding live database count.
static void reportImportedCount(Facade& database, const std::string& filename,
                                const std::string& table, size_t csvRows) {
    // Display source and database counts together so imported row totals can be checked.
    std::cout << filename << " rows read: " << csvRows
              << "; database table count:\n";
    database.sqlCommand("SELECT COUNT(*) AS TableRows FROM " + table);
}

// Recreate the assignment schema exactly, without adding unrequested columns.
static void createTables(Facade& database) {
    // Drop child tables first so reruns start cleanly without FK dependency conflicts.
    database.sqlCommand("DROP TABLE IF EXISTS Enrollment");
    database.sqlCommand("DROP TABLE IF EXISTS Offering");
    database.sqlCommand("DROP TABLE IF EXISTS Student");
    database.sqlCommand("DROP TABLE IF EXISTS Faculty");
    database.sqlCommand("DROP TABLE IF EXISTS Course");

    database.sqlCommand( // Keep the requested Course columns and primary key.
        "CREATE TABLE Course (CourseNo CHAR(6), CrsDesc VARCHAR(50), "
        "CrsUnits INTEGER, PRIMARY KEY (CourseNo))");
    database.sqlCommand( // Enrollment uses the required composite primary key.
        "CREATE TABLE Enrollment (OfferNo INTEGER, StdNo CHAR(11), "
        "EnrGrade DECIMAL(3,2), PRIMARY KEY (OfferNo, StdNo))");
    database.sqlCommand( // Faculty column order follows the assignment schema.
        "CREATE TABLE Faculty (FacNo CHAR(11), FacFirstName VARCHAR(30), "
        "FacLastName VARCHAR(30), FacCity VARCHAR(30), FacState CHAR(2), "
        "FacDept CHAR(10), FacRank CHAR(4), FacSalary DECIMAL(10,2), "
        "FacSupervisor CHAR(11), FacHireDate DATE, FacZipCode CHAR(10), "
        "PRIMARY KEY (FacNo))");
    database.sqlCommand( // Preserve the requested default meeting days.
        "CREATE TABLE Offering (OfferNo INTEGER, CourseNo CHAR(6), "
        "OffTerm CHAR(6), OffYear INTEGER, OffLocation VARCHAR(30), "
        "OffTime VARCHAR(10), FacNo CHAR(11), "
        "OffDays CHAR(6) DEFAULT 'MW', PRIMARY KEY (OfferNo))");
    database.sqlCommand( // Preserve the requested default GPA and primary key.
        "CREATE TABLE Student (StdNo CHAR(11), StdFirstName VARCHAR(50), "
        "StdLastName VARCHAR(50), StdCity VARCHAR(50), StdState CHAR(2), "
        "StdZip CHAR(10), StdMajor CHAR(6), StdClass CHAR(6), "
        "StdGPA DECIMAL(3,2) DEFAULT 0, PRIMARY KEY (StdNo))");
}

// Import all five files as one transaction so partial datasets are rolled back.
static void populateTables(Facade& database, const std::string& csvDirectory) {
    database.sqlCommand("START TRANSACTION"); // Make all five CSV imports atomic.
    size_t courseRows = 0;
    size_t enrollmentRows = 0;
    size_t facultyRows = 0;
    size_t offeringRows = 0;
    size_t studentRows = 0;
    try { // Track counts only after each corresponding file imports successfully.
        courseRows = loadCsv(database, csvDirectory, "course.csv", "Course",
            {{"CourseNo", csv_import::ColumnType::Text},
             {"CrsDesc", csv_import::ColumnType::Text},
             {"CrsUnits", csv_import::ColumnType::Integer}});
        enrollmentRows = loadCsv(database, csvDirectory, "enrollment.csv", "Enrollment",
            {{"OfferNo", csv_import::ColumnType::Integer},
             {"StdNo", csv_import::ColumnType::Text},
             {"EnrGrade", csv_import::ColumnType::Decimal}});
        facultyRows = loadCsv(database, csvDirectory, "faculty.csv", "Faculty",
            {{"FacNo", csv_import::ColumnType::Text},
             {"FacFirstName", csv_import::ColumnType::Text},
             {"FacLastName", csv_import::ColumnType::Text},
             {"FacCity", csv_import::ColumnType::Text},
             {"FacState", csv_import::ColumnType::Text},
             {"FacDept", csv_import::ColumnType::Text},
             {"FacRank", csv_import::ColumnType::Text},
             {"FacSalary", csv_import::ColumnType::Decimal},
             {"FacSupervisor", csv_import::ColumnType::Text},
             {"FacHireDate", csv_import::ColumnType::Date},
             {"FacZipCode", csv_import::ColumnType::Text}});
        offeringRows = loadCsv(database, csvDirectory, "offering.csv", "Offering",
            {{"OfferNo", csv_import::ColumnType::Integer},
             {"CourseNo", csv_import::ColumnType::Text},
             {"OffTerm", csv_import::ColumnType::Text},
             {"OffYear", csv_import::ColumnType::Integer},
             {"OffLocation", csv_import::ColumnType::Text},
             {"OffTime", csv_import::ColumnType::Text},
             {"FacNo", csv_import::ColumnType::Text},
             {"OffDays", csv_import::ColumnType::Text}});
        studentRows = loadCsv(database, csvDirectory, "student.csv", "Student",
            {{"StdNo", csv_import::ColumnType::Text},
             {"StdFirstName", csv_import::ColumnType::Text},
             {"StdLastName", csv_import::ColumnType::Text},
             {"StdCity", csv_import::ColumnType::Text},
             {"StdState", csv_import::ColumnType::Text},
             {"StdMajor", csv_import::ColumnType::Text},
             {"StdClass", csv_import::ColumnType::Text},
             {"StdGPA", csv_import::ColumnType::Decimal},
             {"StdZip", csv_import::ColumnType::Text}});
        database.sqlCommand("COMMIT"); // Publish rows only after every file imports successfully.
    } catch (...) { // Roll back earlier batches and preserve the original failure.
        const std::exception_ptr originalError = std::current_exception();
        try {
            database.sqlCommand("ROLLBACK"); // Remove rows from earlier batches/files after any import failure.
        } catch (const std::exception& rollbackError) {
            std::cerr << "CSV import rollback failed: " << rollbackError.what() << '\n';
        }
        std::rethrow_exception(originalError);
    }

    // Compare each source count with MySQL after the transaction commits.
    reportImportedCount(database, "course.csv", "Course", courseRows);
    reportImportedCount(database, "enrollment.csv", "Enrollment", enrollmentRows);
    reportImportedCount(database, "faculty.csv", "Faculty", facultyRows);
    reportImportedCount(database, "offering.csv", "Offering", offeringRows);
    reportImportedCount(database, "student.csv", "Student", studentRows);
}

struct AssignmentQuery { // Store each requirement as one description, optional update, and SELECT.
    int number;
    std::string description;
    std::string select;
    std::string beforeSelect;
};

// Run the 12 required queries in order, applying each DML statement first.
static void runQueries(Facade& database) {
    const std::vector<AssignmentQuery> queries = {
        {1, "Retrieve all student information for those whose major is 'IS' from the Student table.",
         "SELECT * FROM Student WHERE StdMajor = 'IS'", ""}, // Filter students by major.
        {2, "Retrieve the student numbers (StdNo) of students who have enrolled in more than two courses from the Enrollment table.",
         "SELECT StdNo FROM Enrollment GROUP BY StdNo HAVING COUNT(*) > 2", ""}, // Keep students with over two enrollment rows.
        {3, "List the first and last names of all professors from the Faculty table who have been employed for more than 15 years as of 2025, including those hired in 2010 or earlier.",
         "SELECT FacFirstName, FacLastName FROM Faculty WHERE YEAR(FacHireDate) <= 2010", ""}, // Include faculty hired by 2010.
        {4, "Retrieve all course numbers from the Offering table that were offered in Summer 2020.",
         "SELECT DISTINCT CourseNo FROM Offering WHERE OffTerm = 'SUMMER' AND OffYear = 2020", ""}, // DISTINCT removes repeated course numbers.
        {5, "List the first and last names of all professors from the Faculty table who live in Zip code 98114.",
         "SELECT FacFirstName, FacLastName FROM Faculty WHERE FacZipCode LIKE '98114%'", ""}, // Match ZIP+4 values by prefix.
        {6, "Retrieve the second-highest GPA from the Student table.",
         "SELECT MAX(StdGPA) AS SecondHighestGPA FROM Student "
         "WHERE StdGPA < (SELECT MAX(StdGPA) FROM Student)", ""}, // Exclude the maximum before finding the next GPA.
        {7, "Retrieve the first and last names of individuals who appear in both the Student and Faculty tables.",
         "SELECT DISTINCT s.StdFirstName AS FirstName, s.StdLastName AS LastName "
         "FROM Student s INNER JOIN Faculty f "
         "ON s.StdFirstName = f.FacFirstName AND s.StdLastName = f.FacLastName", ""}, // Match full names across both tables.
        {8, "Retrieve the student number (StdNo), first and last names, and the number of selected courses from the Student and Enrollment tables.",
         "SELECT s.StdNo, s.StdFirstName, s.StdLastName, COUNT(e.OfferNo) AS NumCourses "
         "FROM Student s LEFT JOIN Enrollment e ON s.StdNo = e.StdNo "
         "GROUP BY s.StdNo, s.StdFirstName, s.StdLastName ORDER BY s.StdNo", ""}, // Keep students without enrollments in the output.
        {9, "Retrieve the first and last names of professors, along with their salaries, for the top three highest-paid professors from the Faculty table.",
         "SELECT FacFirstName, FacLastName, FacSalary FROM Faculty "
         "ORDER BY FacSalary DESC LIMIT 3", ""}, // Return the three highest salaries.
        {10, "Insert a junior CS student named ALICE SMITH from TOPEKA, KS, Zip 66610-1234, with student number 888-88-8888 and a GPA of 3.85 into the Student table. Then display the updated table.",
         "SELECT * FROM Student",
         "INSERT INTO Student (StdNo, StdFirstName, StdLastName, StdCity, "
         "StdState, StdZip, StdMajor, StdClass, StdGPA) VALUES "
         "('888-88-8888', 'ALICE', 'SMITH', 'TOPEKA', 'KS', '66610-1234', "
         "'CS', 'JR', 3.85)"}, // Use explicit columns to match the Student schema.
        {11, "Retrieve all student information from the Student table for students who do not have any enrollment records in the Enrollment table.",
         "SELECT * FROM Student s WHERE NOT EXISTS "
         "(SELECT 1 FROM Enrollment e WHERE e.StdNo = s.StdNo)", ""}, // Select students with no matching enrollment.
        {12, "Student BOB NORBERT has moved to Overland Park, Kansas (KS). Update the city and ZIP code, and then display the updated Student table.",
         "SELECT * FROM Student",
         "UPDATE Student SET StdCity = 'OVERLAND PARK', StdState = 'KS', "
         "StdZip = '66210-0000' WHERE StdFirstName = 'BOB' "
         "AND StdLastName = 'NORBERT'"} // Update Bob's location before displaying Student.
    };

    for (const AssignmentQuery& query : queries) { // Print the prompt text and execute its SQL.
        std::cout << query.number << ". " << query.description << '\n';
        if (!query.beforeSelect.empty()) {
            database.sqlCommand(query.beforeSelect); // Apply query-specific INSERT or UPDATE first.
        }
        database.sqlCommand(query.select); // Print the SELECT through the Facade.
    }
}
#endif

#ifndef ASSIGNMENT7_CSV_TESTS_ONLY
// Reject missing connection settings instead of silently selecting a default account/database.
static std::string requiredEnvironmentVariable(const char* name) {
    const char* value = std::getenv(name);
    if (value == nullptr || value[0] == '\0') { // Require explicit runtime configuration.
        throw std::runtime_error(std::string("Required environment variable is not set: ") +
                                 name);
    }
    return value;
}
#endif

// Keep CSV test assertions dependency-free and usable from this same source file.
static void requireTest(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

// Exercise the parser, header validation, value encoding, and error locations.
static void runCsvTests() {
    {
        // Exercise CRLF records, quoted commas, doubled quotes, and embedded newlines.
        std::istringstream input(
            "id,\"Doe, Jane\",\"She said \"\"hello\"\"\"\r\n"
            "next,\"line one\nline two\",tail");
        size_t physicalLine = 1;
        size_t startLine = 0;
        std::vector<csv_import::Field> fields;

        requireTest(csv_import::readRecord(input, fields, physicalLine, startLine, "test.csv"),
                    "first CSV record was not read");
        requireTest(startLine == 1 && fields.size() == 3 &&
                    fields[1].value == "Doe, Jane" &&
                    fields[2].value == "She said \"hello\"",
                    "quoted comma or escaped quote parsing failed");
        requireTest(csv_import::readRecord(input, fields, physicalLine, startLine, "test.csv"),
                    "multiline CSV record was not read");
        requireTest(startLine == 2 && fields[1].value == "line one\nline two",
                    "quoted newline parsing failed");
        requireTest(!csv_import::readRecord(input, fields, physicalLine, startLine, "test.csv"),
                    "unexpected extra CSV record");
    }

    {
        // Headers may differ in case, but their names and order must match the schema.
        const std::vector<csv_import::Column> columns = {
            {"StdNo", csv_import::ColumnType::Text},
            {"StdFirstName", csv_import::ColumnType::Text},
            {"StdLastName", csv_import::ColumnType::Text},
            {"StdCity", csv_import::ColumnType::Text},
            {"StdState", csv_import::ColumnType::Text},
            {"StdMajor", csv_import::ColumnType::Text},
            {"StdClass", csv_import::ColumnType::Text},
            {"StdGPA", csv_import::ColumnType::Decimal},
            {"StdZip", csv_import::ColumnType::Text}
        };
        requireTest(csv_import::isHeader(
                        {{"stdno", false}, {"stdfirstname", false},
                         {"stdlastname", false}, {"stdcity", false},
                         {"stdstate", false}, {"stdmajor", false},
                         {"stdclass", false}, {"stdgpa", false},
                         {"stdzip", false}},
                        columns, "student.csv", 1),
                    "student CSV header order was not recognized");
        bool rejectedReorderedHeader = false;
        try {
            csv_import::isHeader(
                {{"StdNo", false}, {"StdFirstName", false},
                 {"StdLastName", false}, {"StdCity", false},
                 {"StdState", false}, {"StdZip", false},
                 {"StdMajor", false}, {"StdClass", false},
                 {"StdGPA", false}},
                columns, "student.csv", 1);
        } catch (const std::runtime_error& error) {
            rejectedReorderedHeader =
                std::string(error.what()).find("student.csv:1:") != std::string::npos;
        }
        requireTest(rejectedReorderedHeader,
                    "reordered header was not rejected with its location");
    }

    {
        // Verify SQL-mode-independent text encoding, NULL semantics, and numeric validation.
        requireTest(csv_import::sqlLiteral(
                        {"O'Reilly\\Lab", true}, csv_import::ColumnType::Text,
                        "test.csv", 2) ==
                        "CONVERT(X'4F275265696C6C795C4C6162' USING utf8mb4)",
                    "text value was not encoded safely");
        requireTest(csv_import::sqlLiteral(
                        {"", true}, csv_import::ColumnType::Text,
                        "test.csv", 2) == "CONVERT(X'' USING utf8mb4)",
                    "quoted empty string was not preserved");
        requireTest(csv_import::sqlLiteral(
                        {"", false}, csv_import::ColumnType::Text,
                        "test.csv", 2) == "NULL",
                    "unquoted blank was not interpreted as NULL");
        requireTest(csv_import::sqlLiteral(
                        {"  ", true}, csv_import::ColumnType::Text,
                        "test.csv", 2) == "CONVERT(X'2020' USING utf8mb4)",
                    "quoted whitespace-only text was not preserved");
        requireTest(csv_import::sqlLiteral(
                        {" SUMMER ", false}, csv_import::ColumnType::Text,
                        "offering.csv", 2) == "CONVERT(X'53554D4D4552' USING utf8mb4)",
                    "unquoted CSV padding was not trimmed");
        requireTest(csv_import::sqlLiteral(
                        {"NULL", true}, csv_import::ColumnType::Text,
                        "test.csv", 2) == "CONVERT(X'4E554C4C' USING utf8mb4)",
                    "quoted NULL text was mistaken for SQL NULL");
        requireTest(csv_import::sqlLiteral(
                        {"\\N", false}, csv_import::ColumnType::Text,
                        "test.csv", 2) == "NULL",
                    "unquoted NULL marker was not interpreted as SQL NULL");
        requireTest(csv_import::sqlLiteral(
                        {"3.85", false}, csv_import::ColumnType::Decimal,
                        "test.csv", 2) == "3.85",
                    "valid decimal value was not preserved");
        requireTest(csv_import::sqlLiteral(
                        {"4/15/2008", false}, csv_import::ColumnType::Date,
                        "faculty.csv", 2) ==
                        "CONVERT(X'323030382D30342D3135' USING utf8mb4)",
                    "slash-formatted date was not normalized to ISO format");
        requireTest(csv_import::sqlLiteral(
                        {"2008-04-15", false}, csv_import::ColumnType::Date,
                        "faculty.csv", 2) ==
                        "CONVERT(X'323030382D30342D3135' USING utf8mb4)",
                    "ISO date was not preserved");
        requireTest(csv_import::sqlTuple(
                        {{"123-45-6789", false}, {"3.85", false}},
                        {{"StdNo", csv_import::ColumnType::Text},
                         {"StdGPA", csv_import::ColumnType::Decimal}},
                        "student.csv", 4) ==
                        "(CONVERT(X'3132332D34352D36373839' USING utf8mb4), 3.85)",
                    "CSV fields were not mapped to their declared column types");

        bool rejectedInvalidNumber = false;
        try {
            csv_import::sqlLiteral(
                {"1); DROP TABLE Student", false},
                csv_import::ColumnType::Integer, "test.csv", 7);
        } catch (const std::runtime_error& error) {
            rejectedInvalidNumber =
                std::string(error.what()).find("test.csv:7:") != std::string::npos;
        }
        requireTest(rejectedInvalidNumber,
                    "invalid numeric SQL input was not rejected with its location");

        bool rejectedInvalidDate = false;
        try {
            csv_import::sqlLiteral(
                {"2/29/2007", false},
                csv_import::ColumnType::Date, "faculty.csv", 7);
        } catch (const std::runtime_error& error) {
            rejectedInvalidDate =
                std::string(error.what()).find("faculty.csv:7:") != std::string::npos;
        }
        requireTest(rejectedInvalidDate,
                    "invalid calendar date was not rejected with its location");
    }

    {
        // Malformed CSV diagnostics must point to the source file and physical line.
        std::istringstream input("\"first line\nsecond line");
        size_t physicalLine = 1;
        size_t startLine = 0;
        std::vector<csv_import::Field> fields;
        bool reportedStartLine = false;
        try {
            csv_import::readRecord(input, fields, physicalLine, startLine, "faculty.csv");
        } catch (const std::runtime_error& error) {
            reportedStartLine =
                std::string(error.what()).find("faculty.csv:1:") != std::string::npos;
        }
        requireTest(reportedStartLine,
                    "unterminated quoted field did not report its starting line");

        std::istringstream invalidQuote("unquoted\"value");
        physicalLine = 1;
        bool reportedInvalidQuote = false;
        try {
            csv_import::readRecord(invalidQuote, fields, physicalLine, startLine, "course.csv");
        } catch (const std::runtime_error& error) {
            reportedInvalidQuote =
                std::string(error.what()).find("course.csv:1:") != std::string::npos;
        }
        requireTest(reportedInvalidQuote,
                    "invalid quote did not report its file and line");
    }
}

#ifndef ASSIGNMENT7_CSV_TESTS_ONLY
int main(int argc, char* argv[]) {
    if (argc == 2 && std::string(argv[1]) == "--test-csv") { // Offer a CSV-only test mode before database setup.
        try { // Catch and report parser or test assertion failures.
            runCsvTests(); // Run parser tests without opening a MySQL connection.
            std::cout << "All CSV import tests passed.\n";
            return 0;
        } catch (const std::exception& error) {
            std::cerr << "CSV import test failed: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc > 2) { // Reject ambiguous extra arguments instead of ignoring them.
        std::cerr << "Usage: Assignment7 [csv-directory] or Assignment7 --test-csv\n";
        return 1;
    }

    try { // Keep connection, import, and query failures visible to the caller.
        const std::string host = requiredEnvironmentVariable("MYSQL_HOST"); // Do not assume a server or account.
        const std::string user = requiredEnvironmentVariable("MYSQL_USER");
        const std::string password = requiredEnvironmentVariable("MYSQL_PASSWORD");
        const std::string databaseName = requiredEnvironmentVariable("MYSQL_DATABASE");
        const std::string csvDirectory = argc == 2 ? argv[1] : ".";

        std::cout << "Target MySQL database: " << databaseName << '\n'; // Make the configured target explicit.
        std::cerr << "WARNING: Course, Enrollment, Faculty, Offering, and Student "
                     "will be dropped and recreated in this database.\n"; // Warn before destructive DDL.
        Facade database(host, user, password, databaseName);
        std::cout << "Connected database reported by MySQL:\n";
        database.sqlCommand("SELECT DATABASE() AS SelectedDatabase"); // Confirm the active schema before dropping tables.
        createTables(database); // Recreate the five assignment tables.
        populateTables(database, csvDirectory); // Import all CSV files atomically.
        runQueries(database); // Execute and display the 12 requested queries.
        return 0;
    } catch (const sql::SQLException& error) { // Include connector-specific diagnostics for database failures.
        std::cerr << "SQL error: " << error.what()
                  << " (MySQL error code: " << error.getErrorCode()
                  << ", SQLState: " << error.getSQLState() << ")\n";
    } catch (const std::exception& error) { // Report filesystem, validation, and other runtime errors.
        std::cerr << "Error: " << error.what() << '\n';
    }
    return 1;
}
#else
int main() { // The test-only build skips Connector/C++ and runs the same CSV tests.
    try { // Return a failing process status if any focused test fails.
        runCsvTests();
        std::cout << "All CSV import tests passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "CSV import test failed: " << error.what() << '\n';
        return 1;
    }
}
#endif
