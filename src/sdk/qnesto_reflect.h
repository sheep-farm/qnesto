// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <meta>
#include <string_view>

namespace reflect {

// ============================================================================
// 1. HELPER PARA STRINGS EM ANOTAÇÕES
// ============================================================================
// Garante que literais de string dentro de structs de anotação tenham
// armazenamento estático válido para std::meta::extract.
consteval 
const char* static_str(std::string_view sv) {
    return std::define_static_string(sv);
}

// ============================================================================
// 2. INSPEÇÃO DE ANOTAÇÕES (Equivalente a Class / Method / Field do Java)
// ============================================================================

// Equivalente a: element.isAnnotationPresent(Anotacao.class)
template <typename Annotation>
consteval 
bool has_annotation(std::meta::info entity) {
    for (auto anot : std::meta::annotations_of(entity)) {
        if (std::meta::remove_cvref(std::meta::type_of(anot)) == ^^Annotation) {
            return true;
        }
    }
    return false;
}

// Equivalente a: element.getAnnotation(Anotacao.class)
// (Deve ser chamado após verificar has_annotation<Annotation>(entity))
template <typename Annotation>
consteval 
Annotation get_annotation(std::meta::info entity) {
    for (auto anot : std::meta::annotations_of(entity)) {
        if (std::meta::remove_cvref(std::meta::type_of(anot)) == ^^Annotation) {
            return std::meta::extract<Annotation>(anot);
        }
    }
    throw "Anotacao solicitada nao encontrada no elemento";
}

// Overload conveniente para consultar anotações diretamente na própria classe
template <typename Annotation, typename TargetClass>
consteval 
bool class_has_annotation() {
    return has_annotation<Annotation>(^^TargetClass);
}

template <typename Annotation, typename TargetClass>
consteval 
Annotation get_class_annotation() {
    return get_annotation<Annotation>(^^TargetClass);
}

// ============================================================================
// 3. CONSULTA DE MEMBROS DA CLASSE (Métodos e Campos)
// ============================================================================

// Retorna todos os métodos da classe (excluindo construtores/destrutor/operator=)
template <typename T>
consteval 
auto methods_of() {
    constexpr auto ctx = std::meta::access_context::current();
    return std::define_static_array(std::meta::members_of(^^T, ctx));
}

// Verifica se um membro é um método comum (não-especial e não-estático)
consteval 
bool is_regular_method(std::meta::info member) {
    return std::meta::is_function(member) &&
           !std::meta::is_special_member_function(member) &&
           !std::meta::is_static_member(member);
}

// Retorna todos os atributos (campos de dados não-estáticos) da classe
template <typename T>
consteval 
auto fields_of() {
    constexpr auto ctx = std::meta::access_context::current();
    return std::define_static_array(std::meta::nonstatic_data_members_of(^^T, ctx));
}

// Retorna o nome do membro ou classe como std::string_view
consteval
std::string_view name_of(std::meta::info entity) {
    return std::meta::identifier_of(entity);
}

} // namespace reflect
