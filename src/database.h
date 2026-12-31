///
/// Copyright 2015-2026 Oliver Giles
///
/// This file is part of Laminar
///
/// Laminar is free software: you can redistribute it and/or modify
/// it under the terms of the GNU General Public License as published by
/// the Free Software Foundation, either version 3 of the License, or
/// (at your option) any later version.
///
/// Laminar is distributed in the hope that it will be useful,
/// but WITHOUT ANY WARRANTY; without even the implied warranty of
/// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
/// GNU General Public License for more details.
///
/// You should have received a copy of the GNU General Public License
/// along with Laminar.  If not, see <http://www.gnu.org/licenses/>
///
#pragma once

#include <concepts>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>

// Definition needed for musl
typedef unsigned int uint;
typedef unsigned long ulong;

// This is a small database wrapper using some clever template action
// to somewhat reduce verbosity. Usage:
//   db.stmt("SELECT result WHERE name = ?")
//     .bind(name)
//     .fetch([](int result) {
//          // function called for each retrieved row
//          doSomething(result);
//      });
class Database {
public:
    virtual ~Database() = default;

    // The part of a statement that each database has to implement.
    // Parameters are numbered from 1, and columns are numbered from 0
    class StatementImpl {
    public:
        virtual ~StatementImpl() = default;
        virtual void bindInt(int i, int64_t value) = 0;
        // The data may be binary, and must exist until the statement is executed
        virtual void bindText(int i, const char* data, size_t size) = 0;
        virtual bool exec() = 0;
        // Move to the next row, returns false if there are no more rows
        virtual bool row() = 0;
        virtual int64_t fetchInt(int col) = 0;
        virtual double fetchDouble(int col) = 0;
        virtual std::string fetchText(int col) = 0;
    };

private:
    // Represents a database statement. Call Database::stmt() to get
    // one, then call bind(), fetch() or exec() on the returned object
    class Statement {
    private:
        // Internal template helper that defines the type
        // in the variadic type array Args at offset N
        template<int N, typename T, typename...Args>
        struct typeindex : typeindex<N-1, Args...> {};
        template<typename T, typename...Args>
        struct typeindex<0, T, Args...> { typedef T type; };

    public:
        Statement(std::unique_ptr<StatementImpl> impl) : impl(std::move(impl)) {}

        // Bind several parameters in a single call. They are bound
        // by index in the order passed into this function. Must be
        // passed by reference because arguments may be std::strings,
        // which must be passed by reference because the bound string's
        // lifetime must exist until the statement is executed
        template<typename...Args>
        Statement& bind(const Args&...args) {
            return bindRecursive<Args...>(1, args...);
        }
        // Fetch columns. Supply a callback that will be executed for
        // each row in the resultset, with arguments matching the
        // expected column types
        template<typename...Args>
        void fetch(typename typeindex<0, std::function<void(Args...)>>::type callback) {
            FetchMarshaller<Args...> fm(this, callback);
        }
        // execute without fetching any parameters. Intended for
        // non-SELECT statements;
        bool exec() { return impl->exec(); }

    private:
        // Internal template helper used to unpack arguments into
        // the fetch callback.
        template<int...N> struct rng { };
        // Internal template helper to generate a rng<> object:
        // genrng<4>::type is rng<0,1,2,3>
        template<int J, int...N>
        struct genrng : genrng<J-1, J-1, N...> {};
        template<int...N>
        struct genrng<0, N...> { typedef rng<N...> type; };

        template<typename...Args>
        struct FetchMarshaller {
            FetchMarshaller(Statement* st, std::function<void(Args...)> cb){
                marshal(st, cb, typename genrng<sizeof...(Args)>::type());
            }
            template<int...N>
            void marshal(Statement* st, std::function<void(Args...)> cb, rng<N...>) {
                while(st->impl->row()) {
                    cb(st->fetchColumn<typename typeindex<N, Args...>::type>(N)...);
                }
            }
        };
        template<typename...Args>
        friend struct FetchMarshaller;

        template<typename T, typename...Args>
        Statement& bindRecursive(int i, const T& v, const Args&...args) {
            bindValue(i, v); // specialization must exist for T
            return bindRecursive(i + 1, args...);
        }
        // template terminating condition
        Statement& bindRecursive(int) {
            return *this;
        }

        // Bind value overloads
        void bindValue(int i, std::integral auto e) { impl->bindInt(i, static_cast<int64_t>(e)); }
        void bindValue(int i, const std::string& e) { impl->bindText(i, e.data(), e.size()); }
        void bindValue(int i, const char* e) { impl->bindText(i, e, std::char_traits<char>::length(e)); }

        template<typename T>
        T fetchColumn(int col) {
            if constexpr(std::is_same_v<T, std::string>)
                return impl->fetchText(col);
            else if constexpr(std::is_floating_point_v<T>)
                return static_cast<T>(impl->fetchDouble(col));
            else {
                static_assert(std::is_integral_v<T>);
                return static_cast<T>(impl->fetchInt(col));
            }
        }

        std::unique_ptr<StatementImpl> impl;
    };

public:
    Statement stmt(const char* q) { return Statement(prepare(q)); }
    // shorthand
    bool exec(const char* q) { return stmt(q).exec(); }

private:
    virtual std::unique_ptr<StatementImpl> prepare(const char* query) = 0;
};

// Opens the database, and creates or upgrades the builds table if needed
std::unique_ptr<Database> openSqliteDatabase(const char* path);
