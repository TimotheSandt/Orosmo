// Message d'erreur fabriqué seulement en cas d'échec (privé, partagé par les encodeurs OpenGL et Vulkan). Une commande correcte ne
// doit rien allouer : chaque vérification d'un encodeur donne un texte littéral, ou une fonction qui compose le message.
#pragma once

#include <string>
#include <type_traits>
#include <utility>

namespace orosmo::rhi::detail
{

template <typename Message> std::string makeMessage(Message &&message)
{
    if constexpr (std::is_invocable_v<Message>)
        return std::string(std::forward<Message>(message)());
    else
        return std::string(std::forward<Message>(message));
}

} // namespace orosmo::rhi::detail
