#include <PhClassDB.hpp>
#include <PhObject.hpp>
#include <PhVariant.hpp>
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

//--- Test Classes for Hierarchy ---

// 1st Level Derived Class
class Animal : public PhObject {
  PH_CLASS(Animal, PhObject)
  PH_PROPERTY(bool, IsAlive, true)
  PH_METHOD(std::string, speak)

public:
  Animal(int64_t id, const std::string &name) : PhObject(id) { setName(name); }
};

std::string Animal::speak() { return "The animal makes a sound."; }

// Register the Animal class
PH_REGISTER_CLASS(Animal, int64_t, std::string)

// 2nd Level Derived Class
class Dog : public Animal {
  PH_CLASS(Dog, Animal)
  PH_PROPERTY(std::string, Breed, "Unknown")
  PH_METHOD(std::string, speak) // Override method
  PH_METHOD(std::string, bark)

public:
  Dog(int64_t id, const std::string &name, const std::string &breed)
      : Animal(id, name), _Breed(breed) {}
};

std::string Dog::speak() { return "The dog barks."; }
std::string Dog::bark() { return "Woof!"; }

// Register the Dog class
PH_REGISTER_CLASS(Dog, int64_t, std::string, std::string)

//--- Test Cases ---

// Test Fixture for PhClassDB tests
class PhClassDBTest : public ::testing::Test {
protected:
  const PhClassDB &db = PhClassDB::getInstance();
};

TEST_F(PhClassDBTest, RegistrationAndDiscovery) {
  ASSERT_TRUE(db.hasClass("PhObject"));
  ASSERT_TRUE(db.hasClass("Animal"));
  ASSERT_TRUE(db.hasClass("Dog"));
  ASSERT_FALSE(db.hasClass("Cat")); // Unregistered class

  EXPECT_GE(db.getClassCount(), 3);

  auto classNames = db.getClassNames();
  // Use std::find to check for presence, as order is not guaranteed.
  EXPECT_NE(std::find(classNames.begin(), classNames.end(), "PhObject"),
            classNames.end());
  EXPECT_NE(std::find(classNames.begin(), classNames.end(), "Animal"),
            classNames.end());
  EXPECT_NE(std::find(classNames.begin(), classNames.end(), "Dog"),
            classNames.end());

  const PhClassInfo *dogInfo = db.getClassInfo("Dog");
  ASSERT_NE(dogInfo, nullptr);
  EXPECT_EQ(dogInfo->name, "Dog");
}

TEST_F(PhClassDBTest, ObjectCreation) {
  // Create a Dog instance via the database
  auto obj = db.create("Dog", int64_t(101), std::string("Fido"),
                       std::string("Golden Retriever"));

  ASSERT_NE(obj, nullptr);

  // Check if it's the correct type by trying to cast it
  Dog *fido = dynamic_cast<Dog *>(obj.get());
  ASSERT_NE(fido, nullptr);

  // Verify constructor arguments were set correctly
  EXPECT_EQ(fido->getId(), 101);
  EXPECT_EQ(fido->getName(), "Fido");
  EXPECT_EQ(fido->getBreed(), "Golden Retriever");
}

TEST_F(PhClassDBTest, TypeSafeObjectCreation) {
  auto fido = db.create<Dog>(int64_t(102), std::string("Fido Jr."),
                             std::string("Labrador"));
  ASSERT_NE(fido, nullptr);
  EXPECT_EQ(fido->getId(), 102);
  EXPECT_EQ(fido->getBreed(), "Labrador");
}

TEST_F(PhClassDBTest, CreationFailure) {
  // Try to create an object with the wrong number of arguments
  EXPECT_THROW(db.create("Dog", int64_t(201), std::string("Buddy")),
               std::runtime_error);

  // Try to create an unregistered class
  auto cat = db.create("Cat");
  EXPECT_EQ(cat, nullptr);
}

// Test Fixture for hierarchy tests (properties and methods)
class PhClassHierarchyTest : public ::testing::Test {
protected:
  std::unique_ptr<Dog> dog;

  void SetUp() override {
    dog = std::make_unique<Dog>(505, "Rex", "German Shepherd");
  }
};

TEST_F(PhClassHierarchyTest, GetPropertyInheritance) {
  // Property from Grandparent (PhObject)
  PhVariant idProp = dog->getProperty("Id");
  ASSERT_TRUE(idProp.isValid());
  EXPECT_EQ(idProp.toInt64(), 505);

  // Property from Parent (Animal)
  PhVariant isAliveProp = dog->getProperty("IsAlive");
  ASSERT_TRUE(isAliveProp.isValid());
  EXPECT_EQ(isAliveProp.toBool(), true);

  // Property from Self (Dog)
  PhVariant breedProp = dog->getProperty("Breed");
  ASSERT_TRUE(breedProp.isValid());
  EXPECT_EQ(breedProp.toString(), "German Shepherd");

  // Non-existent property
  PhVariant colorProp = dog->getProperty("Color");
  EXPECT_FALSE(colorProp.isValid());
}

TEST_F(PhClassHierarchyTest, SetPropertyInheritance) {
  // Set property on Grandparent (PhObject)
  dog->setProperty("Name", PhVariant("Max"));
  EXPECT_EQ(dog->getName(), "Max");
  EXPECT_EQ(dog->getProperty("Name").toString(), "Max");

  // Set property on Parent (Animal)
  dog->setProperty("IsAlive", PhVariant(false));
  EXPECT_EQ(dog->getIsAlive(), false);
  EXPECT_EQ(dog->getProperty("IsAlive").toBool(), false);

  // Set property on Self (Dog)
  dog->setProperty("Breed", PhVariant("Poodle"));
  EXPECT_EQ(dog->getBreed(), "Poodle");
  EXPECT_EQ(dog->getProperty("Breed").toString(), "Poodle");
}

TEST_F(PhClassHierarchyTest, InvokeMethodInheritance) {
  // Method from Grandparent (PhObject)
  PhVariant addResult = dog->invoke("add", {2.0, 3.0});
  ASSERT_TRUE(addResult.isValid());
  EXPECT_EQ(addResult.toDouble(), 5.0);

  // Method from Self (Dog), which overrides Parent (Animal)
  PhVariant speakResult = dog->invoke("speak");
  ASSERT_TRUE(speakResult.isValid());
  EXPECT_EQ(speakResult.toString(), "The dog barks.");

  // Method unique to Self (Dog)
  PhVariant barkResult = dog->invoke("bark");
  ASSERT_TRUE(barkResult.isValid());
  EXPECT_EQ(barkResult.toString(), "Woof!");

  // Non-existent method
  PhVariant fetchResult = dog->invoke("fetch");
  EXPECT_FALSE(fetchResult.isValid());
}
