# The FruityFish phone app (a FruitBasket app). Needs the FruitBasket SDK: the FruitBasket submodule
# (git submodule update --init), or FRUITBASKET=<a FruitBasket checkout>.
APP := fruitymusic-phone
FRUITBASKET ?= $(abspath ../FruitBasket)
export FRUITBASKET
include $(FRUITBASKET)/sdk/app.mk

# the icon is read by layout.py: a new one rebuilds the screen
$(B)/screen.h $(B)/app_gen.h $(B)/pictures.h $(B)/app.json: icon.png
